/* Mi 10 (SM8250): CPU speed for the PEP. Replaces the SCMI/CPUCP transport of newer chips, which SM8250 does not have.
 * Each CPU group has a hardware speed block (EPSS): step table at 0x100, requested step at 0x320. The block sets the voltage itself.
 * Windows (fxppm) chooses the step through the PEP; this file writes it, moves the L3 cache speed along, lowers the limit when the chip is
 * hot, and asks for fast memory while the big cores are busy. */
#include "soc_transport.h"
#include "soc_model.h"
#include "perf_target.h"
#include "hw_backend.h"
#include "hw_backend_windows_wdf.h"
#include "lpi.h"
#include "trace.h"
#include <ntstrsafe.h>
#include <arm64intr.h>
#include "soc_transport.tmh"

#define EPSS_BYTES 0x1000u
#define EPSS_ENABLE 0x000u
#define EPSS_TABLE 0x100u
#define EPSS_REQUEST 0x320u
#define EPSS_STEPS 24u
#define L3_PHYS 0x18590000u
#define L3_TOP_KHZ 1612800u
#define TSENS_PHYS 0x0C263000u
#define TICK_MS 60
/* 0.1 degree C, measured on this phone: above about 85 C the hardware limits the big cores by itself */
#define HOT 880
#define COOL 840
#define PANIC 960

typedef struct group {
    PUCHAR base;
    KSPIN_LOCK lock;
    scmi_perf_domain_t table;
    volatile LONG cap;    /* highest step allowed by temperature */
    volatile LONG wanted; /* step Windows asked for, -1 = none yet */
    ULONG original;
} group_t;

static group_t groups[PERF_TARGET_DOMAINS];
static struct {
    PUCHAR base;
    KSPIN_LOCK lock;
    ULONG khz[EPSS_STEPS], top, original, step;
} l3;
static PUCHAR tsens;
static volatile LONG state; /* 0 off, 1 starting, 2 running, 3 failed or stopped */
static volatile LONG suspended;
static volatile LONG idle_paused;
static ULONGLONG affinities[PERF_TARGET_CPUS];
static KEVENT stop_event;
static PKTHREAD thread;

static const ULONG l3_small[][2] = {{1804800, 1612800}, {1612800, 1516800}, {1516800, 1324800}};
static const ULONG l3_big[][2] = {{2841600, 1612800}, {2419200, 1516800}, {2054400, 1324800}};

static ULONG rd(PUCHAR base, ULONG offset)
{
    return READ_REGISTER_ULONG((PULONG)(base + offset));
}

static VOID wr(PUCHAR base, ULONG offset, ULONG value)
{
    WRITE_REGISTER_ULONG((PULONG)(base + offset), value);
}

static PUCHAR map(ULONGLONG address, BOOLEAN write)
{
    PHYSICAL_ADDRESS physical;
    physical.QuadPart = (LONGLONG)address;
    return MmMapIoSpaceEx(physical, EPSS_BYTES,
                          (write ? PAGE_READWRITE : PAGE_READONLY) | PAGE_NOCACHE);
}

static VOID unmap(PUCHAR* base)
{
    if (*base)
        MmUnmapIoSpace(*base, EPSS_BYTES);
    *base = NULL;
}

/* Returns the number of steps; the table repeats its last entry after the end. */
static ULONG read_table(PUCHAR base, ULONG* khz)
{
    ULONG count = 0u, previous = ~0u;
    for (ULONG i = 0u; i < EPSS_STEPS; ++i) {
        ULONG value = rd(base, EPSS_TABLE + i * 4u);
        if (value == previous)
            break;
        previous = value;
        khz[i] = value >> 30 ? (value & 0xffu) * 19200u : 300000u;
        if (i && khz[i] <= khz[i - 1u])
            break;
        count = i + 1u;
    }
    return count;
}

static ULONG_PTR capture_affinity(ULONG_PTR unused)
{
    PROCESSOR_NUMBER number;
    ULONG cpu;
    UNREFERENCED_PARAMETER(unused);
    KeGetCurrentProcessorNumberEx(&number);
    cpu = KeGetProcessorIndexFromNumber(&number);
    if (cpu < PERF_TARGET_CPUS)
        affinities[cpu] = _ReadStatusReg(ARM64_SYSREG(3, 0, 0, 0, 5));
    return 0u;
}

static ULONG current_khz(ULONG domain)
{
    group_t* g = &groups[domain];
    LONG wanted = InterlockedCompareExchange(&g->wanted, 0, 0);
    LONG cap = InterlockedCompareExchange(&g->cap, 0, 0);
    ULONG step = wanted < 0 ? g->original : (ULONG)min(wanted, cap);
    return g->table.levels[step].frequency_hz / 1000u;
}

/* The cache follows the fastest group. Never below the step the firmware left. */
static VOID l3_follow(VOID)
{
    ULONG khz = 0u, step;
    KIRQL irql;
    if (!l3.base)
        return;
    KeAcquireSpinLock(&l3.lock, &irql);
    for (ULONG i = 0u; i < PERF_TARGET_DOMAINS; ++i) {
        ULONG cpu = current_khz(i);
        for (ULONG k = 0u; k < 3u; ++k) {
            const ULONG* entry = i ? l3_big[k] : l3_small[k];
            if (cpu >= entry[0]) {
                khz = max(khz, entry[1]);
                break;
            }
        }
    }
    for (step = l3.original; step < l3.top && l3.khz[step] < khz; ++step)
        ;
    if (step != l3.step) {
        wr(l3.base, EPSS_REQUEST, step);
        l3.step = step;
    }
    KeReleaseSpinLock(&l3.lock, irql);
}

/* Caller holds the group lock. */
static VOID apply(group_t* g)
{
    LONG wanted = InterlockedCompareExchange(&g->wanted, 0, 0);
    LONG cap = InterlockedCompareExchange(&g->cap, 0, 0);
    ULONG step;
    if (wanted < 0)
        return;
    step = (ULONG)min(wanted, cap);
    if (rd(g->base, EPSS_REQUEST) != step)
        wr(g->base, EPSS_REQUEST, step);
}

/* Hottest CPU sensor in 0.1 C, -1 when fewer than 4 sensors give a value. */
static LONG hottest(VOID)
{
    LONG highest = -1;
    ULONG valid = 0u;
    for (ULONG i = 1u; i <= 14u; ++i) {
        ULONG value = rd(tsens, 0xA0u + i * 4u);
        LONG t = (LONG)(value << 20) >> 20;
        if (!(value & (1u << 21)) || t < -300 || t > 1500)
            continue;
        ++valid;
        highest = max(highest, t);
    }
    return valid >= 4u ? highest : -1;
}

static VOID limit_by_temperature(LONG t, ULONG tick, ULONG* unreadable)
{
    *unreadable = t < 0 ? *unreadable + 1u : 0u;
    for (ULONG i = 0u; i < PERF_TARGET_DOMAINS; ++i) {
        group_t* g = &groups[i];
        LONG top = (LONG)g->table.level_count - 1, middle = top / 2, cap = g->cap, old = cap;
        KIRQL irql;
        if (*unreadable > 5u)
            cap = min(cap, middle);
        else if (t >= PANIC)
            cap = cap > middle ? middle : max(cap - 1, 0);
        else if (t >= HOT)
            cap = max(cap - 1, 0);
        else if (t >= 0 && t < COOL && !(tick % 5u) && cap < top)
            ++cap;
        if (cap == old)
            continue;
        KeAcquireSpinLock(&g->lock, &irql);
        InterlockedExchange(&g->cap, cap);
        apply(g);
        KeReleaseSpinLock(&g->lock, irql);
    }
    l3_follow();
}

/* Full memory (MC0) and system cache (SH0) speed while the big cores are busy. The vote through the PEP's own bus requests was accepted but had no effect
 * (measured 2026-12-27: 230 ns, 9 GB/s instead of 180 ns, 12 GB/s), so it goes to the RPMh controller directly, like Linux icc-rpmh: slots 5 and 6, which nobody else
 * uses (0 and 1 belong to the PEP, 7 to umi-audio and umi-sensors). Addresses come from the command database. */
#define RSC_PHYS 0x18220000u
#define TCS(n) (0xD00u + 0x2A0u * (n))
#define VOTE(y) ((3u << 29) | (y))
static PUCHAR rsc;
static ULONG acv, mc0, sh0;
static ULONG memory_misses;

static ULONG db_find(const UCHAR* db, ULONG bytes, const char* name)
{
    if (bytes < 0x200u || db[4] != 0xDB || db[5] != 0x30 || db[6] != 3 || db[7] != 0x0C)
        return 0u;
    for (ULONG i = 0u; i < 8u; ++i) {
        const USHORT* h = (const USHORT*)(db + 8u + i * 16u); /* slave, header offset, data offset, count */
        for (ULONG j = 0u; j < h[3]; ++j) {
            ULONG at = 144u + h[1] + j * 24u, k = 0u;
            if (at + 24u > bytes)
                break;
            while (k < 8u && name[k] && db[at + k] == (UCHAR)name[k])
                ++k;
            if (!name[k] && (k == 8u || !db[at + k]))
                return *(UNALIGNED const ULONG*)(db + at + 16u);
        }
    }
    return 0u;
}

static VOID memory_init(VOID)
{
    PUCHAR dict = map(0x0C3F0000u, FALSE), io, copy;
    PHYSICAL_ADDRESS at;
    ULONG pa = 0u;
    const ULONG bytes = 0x20000u;
    if (dict) {
        pa = rd(dict, 0xCu);
        unmap(&dict);
    }
    at.QuadPart = pa && pa != ~0u ? pa : 0x80820000u;
    io = MmMapIoSpaceEx(at, bytes, PAGE_READONLY | PAGE_NOCACHE);
    copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, bytes, 'bdmC');
    if (io && copy) {
        for (ULONG i = 0u; i < bytes; i += 4u)
            *(ULONG*)(copy + i) = rd(io, i);
        acv = db_find(copy, bytes, "ACV");
        mc0 = db_find(copy, bytes, "MC0");
        sh0 = db_find(copy, bytes, "SH0");
        at.QuadPart = RSC_PHYS;
        if (acv && mc0 && sh0)
            rsc = MmMapIoSpaceEx(at, 0x4000u, PAGE_READWRITE | PAGE_NOCACHE);
    }
    if (io)
        MmUnmapIoSpace(io, bytes);
    if (copy)
        ExFreePoolWithTag(copy, 'bdmC');
}

static BOOLEAN rpmh_send(ULONG address, ULONG value)
{
    ULONG slot, t;
    PUCHAR c = NULL;
    for (slot = 5u; slot < 7u; ++slot)
        if (rd(rsc, TCS(slot) + 0x18u) && !rd(rsc, TCS(slot) + 0x1Cu)) {
            c = rsc + TCS(slot);
            break;
        }
    if (!c)
        return FALSE;
    wr(c, 0x30u, 8u | (1u << 8) | (1u << 16));
    wr(c, 0x34u, address);
    wr(c, 0x38u, value);
    wr(c, 0x10u, 1u);
    wr(c, 0x1Cu, 1u);
    wr(c, 0x14u, 0u);
    wr(c, 0x14u, 1u << 16);
    wr(c, 0x14u, (1u << 16) | (1u << 24));
    for (t = 0u; t < 1000u && !(rd(c, 0x3Cu) & (1u << 16)); ++t)
        KeStallExecutionProcessor(5);
    wr(c, 0x1Cu, 0u);
    wr(c, 0x10u, 0u);
    wr(c, 0x14u, 0u);
    wr(c, 0x30u, 0u);
    wr(c, 0x34u, 0u);
    wr(c, 0x38u, 0u);
    wr(rsc, 0xD08u, 1u << slot);
    return t < 1000u;
}

/* up: cache first, then memory; down the other way round. Down leaves the smallest vote instead of none, as Linux does (keepalive): devices
 * that read memory by themselves, such as the 5G modem, need the path while the processors rest. */
#define VOTE_FLOOR ((3u << 29) | (1u << 14) | 1u)
static BOOLEAN memory_speed(BOOLEAN fast)
{
    BOOLEAN ok;
    if (!rsc)
        return FALSE;
    ok = fast ? rpmh_send(acv, VOTE(8u)) && rpmh_send(sh0, VOTE(0x3FFFu)) && rpmh_send(mc0, VOTE(0x3FFFu))
              : rpmh_send(mc0, VOTE_FLOOR) && rpmh_send(sh0, VOTE_FLOOR);
    if (!ok)
        ++memory_misses;
    return ok;
}

static VOID worker(PVOID unused)
{
    LARGE_INTEGER period;
    ULONG tick = 0u, unreadable = 0u, quiet = 0u;
    BOOLEAN fast = FALSE;
    UNREFERENCED_PARAMETER(unused);
    period.QuadPart = -(LONGLONG)TICK_MS * 10000;
    while (KeWaitForSingleObject(&stop_event, Executive, KernelMode, FALSE, &period) ==
           STATUS_TIMEOUT) {
        BOOLEAN busy;
        if (!molokai_transport_ready())
            continue;
        ++tick;
        if (lpi_io_enter()) {
            limit_by_temperature(hottest(), tick, &unreadable);
            lpi_io_leave();
        }
        busy = groups[1].wanted > (LONG)groups[1].table.level_count / 2 ||
               groups[2].wanted > (LONG)groups[2].table.level_count / 2;
        quiet = busy ? 0u : quiet + 1u;
        if (busy && !fast)
            fast = memory_speed(TRUE);
        else if (fast && quiet > 1500u / TICK_MS && memory_speed(FALSE))
            fast = FALSE;
    }
    if (fast)
        (VOID)memory_speed(FALSE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID release_all(VOID)
{
    for (ULONG i = 0u; i < PERF_TARGET_DOMAINS; ++i)
        unmap(&groups[i].base);
    unmap(&l3.base);
    unmap(&tsens);
    if (rsc)
        MmUnmapIoSpace(rsc, 0x4000u);
    rsc = NULL;
}

static BOOLEAN init_group(ULONG domain)
{
    group_t* g = &groups[domain];
    ULONG khz[EPSS_STEPS], count;
    KeInitializeSpinLock(&g->lock);
    g->base = map(0x18591000u + domain * 0x1000u, TRUE);
    if (!g->base || !(rd(g->base, EPSS_ENABLE) & 1u))
        return FALSE;
    count = read_table(g->base, khz);
    g->original = rd(g->base, EPSS_REQUEST);
    if (count < 11u || g->original >= count)
        return FALSE;
    RtlZeroMemory(&g->table, sizeof(g->table));
    g->table.id = domain;
    g->table.level_count = count;
    g->table.transition_latency_us = 100u;
    for (ULONG i = 0u; i < count; ++i) {
        g->table.levels[i].performance = khz[i];
        g->table.levels[i].wire_level = i;
        g->table.levels[i].frequency_hz = khz[i] * 1000u;
    }
    g->table.sustained_hz = khz[count - 1u] * 1000u;
    g->table.sustained_performance = khz[count - 1u];
    g->table.valid = 1u;
    g->cap = (LONG)count - 1;
    g->wanted = -1;
    return molokai_model_bind(domain, &g->table) != 0;
}

static VOID init_l3(VOID)
{
    ULONG count;
    KeInitializeSpinLock(&l3.lock);
    l3.base = map(L3_PHYS, TRUE);
    if (!l3.base)
        return;
    count = read_table(l3.base, l3.khz);
    l3.original = l3.step = rd(l3.base, EPSS_REQUEST);
    l3.top = count ? count - 1u : 0u;
    if (!(rd(l3.base, EPSS_ENABLE) & 1u) || !count || l3.khz[l3.top] != L3_TOP_KHZ ||
        l3.original > l3.top) {
        TraceEvents(TRACE_LEVEL_WARNING, TRACE_PPM, "epss: unexpected L3 table, left alone");
        unmap(&l3.base);
    }
}

BOOLEAN molokai_transport_ready(VOID)
{
    return InterlockedCompareExchange(&state, 0, 0) == 2 &&
           !InterlockedCompareExchange(&suspended, 0, 0) &&
           !InterlockedCompareExchange(&idle_paused, 0, 0);
}

NTSTATUS molokai_transport_init(VOID)
{
    HANDLE handle;
    NTSTATUS status = STATUS_DEVICE_NOT_READY;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_DEVICE_STATE;
    if (KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS) != PERF_TARGET_CPUS)
        return STATUS_NOT_SUPPORTED;
    if (InterlockedCompareExchange(&state, 1, 0) != 0)
        return molokai_transport_ready() ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
    molokai_model_reset();
    KeInitializeEvent(&stop_event, NotificationEvent, FALSE);
    KeIpiGenericCall(capture_affinity, 0u);
    tsens = map(TSENS_PHYS, FALSE);
    if (!tsens || hottest() < 0)
        goto fail; /* no speed control without a temperature reading */
    for (ULONG i = 0u; i < PERF_TARGET_DOMAINS; ++i)
        if (!init_group(i))
            goto fail;
    for (ULONG cpu = 0u; cpu < PERF_TARGET_CPUS; ++cpu) {
        uint32_t domain, core;
        if (!perf_target_core(affinities[cpu], &domain, &core) ||
            !molokai_model_bind_cpu(cpu, domain, core))
            goto fail;
    }
    init_l3();
    memory_init();
    status = PsCreateSystemThread(&handle, THREAD_ALL_ACCESS, NULL, NULL, NULL, worker, NULL);
    if (!NT_SUCCESS(status))
        goto fail;
    status = ObReferenceObjectByHandle(handle, THREAD_ALL_ACCESS, *PsThreadType, KernelMode,
                                       (PVOID*)&thread, NULL);
    if (!NT_SUCCESS(status)) {
        KeSetEvent(&stop_event, IO_NO_INCREMENT, FALSE);
        (VOID)ZwWaitForSingleObject(handle, FALSE, NULL);
        ZwClose(handle);
        thread = NULL;
        goto fail;
    }
    ZwClose(handle);
    InterlockedExchange(&state, 2);
    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_PPM,
                "epss: running, top %lu/%lu/%lu kHz, was %lu/%lu/%lu, L3 %u",
                groups[0].table.sustained_performance, groups[1].table.sustained_performance,
                groups[2].table.sustained_performance, groups[0].original, groups[1].original,
                groups[2].original, l3.base != NULL);
    return STATUS_SUCCESS;
fail:
    InterlockedExchange(&state, 3);
    release_all();
    TraceEvents(TRACE_LEVEL_WARNING, TRACE_PPM, "epss: not started status=%08X", status);
    return status;
}

VOID molokai_transport_deinit(VOID)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || InterlockedCompareExchange(&state, 3, 2) != 2)
        return;
    KeSetEvent(&stop_event, IO_NO_INCREMENT, FALSE);
    (VOID)KeWaitForSingleObject(thread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(thread);
    thread = NULL;
    lpi_io_acquire();
    for (ULONG i = 0u; i < PERF_TARGET_DOMAINS; ++i) {
        KIRQL irql;
        KeAcquireSpinLock(&groups[i].lock, &irql);
        wr(groups[i].base, EPSS_REQUEST, groups[i].original);
        KeReleaseSpinLock(&groups[i].lock, irql);
    }
    if (l3.base)
        wr(l3.base, EPSS_REQUEST, l3.original);
    lpi_io_leave();
    release_all();
}

VOID molokai_transport_suspend(BOOLEAN pause)
{
    InterlockedExchange(&suspended, pause ? 1 : 0);
}

BOOLEAN molokai_transport_idle_begin(VOID)
{
    if (InterlockedCompareExchange(&state, 0, 0) == 2)
        InterlockedExchange(&idle_paused, 1);
    return TRUE;
}

VOID molokai_transport_idle_end(VOID)
{
    InterlockedExchange(&idle_paused, 0);
}

ULONG molokai_transport_latency(ULONG domain)
{
    const scmi_perf_domain_t* d = molokai_transport_domain(domain);
    return d ? d->transition_latency_us * 10u : 0u;
}

const scmi_perf_domain_t* molokai_transport_domain(ULONG domain)
{
    return molokai_transport_ready() && domain < PERF_TARGET_DOMAINS ? &groups[domain].table : NULL;
}

NTSTATUS molokai_transport_get_level(ULONG domain, ULONG* level)
{
    ULONG step;
    if (!level || domain >= PERF_TARGET_DOMAINS || KeGetCurrentIrql() > DISPATCH_LEVEL ||
        !molokai_transport_ready() || !lpi_io_enter())
        return STATUS_DEVICE_NOT_READY;
    step = rd(groups[domain].base, EPSS_REQUEST);
    lpi_io_leave();
    if (step >= groups[domain].table.level_count)
        return STATUS_DEVICE_NOT_READY;
    *level = step;
    return STATUS_SUCCESS;
}

NTSTATUS molokai_transport_set_level(ULONG domain, ULONG level)
{
    group_t* g;
    KIRQL irql;
    if (domain >= PERF_TARGET_DOMAINS || KeGetCurrentIrql() > DISPATCH_LEVEL ||
        !molokai_transport_ready() || !lpi_io_enter())
        return STATUS_DEVICE_NOT_READY;
    g = &groups[domain];
    if (level >= g->table.level_count) {
        lpi_io_leave();
        return STATUS_INVALID_PARAMETER;
    }
    KeAcquireSpinLock(&g->lock, &irql);
    InterlockedExchange(&g->wanted, (LONG)level);
    apply(g);
    KeReleaseSpinLock(&g->lock, irql);
    l3_follow();
    lpi_io_leave();
    return STATUS_SUCCESS;
}
