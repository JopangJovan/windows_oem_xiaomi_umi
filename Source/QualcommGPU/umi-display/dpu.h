/* SM8250 (umi) display hardware access: DPU 6.0 pipe VIG0 on CTL0, and the display's own APPS SMMU context bank.
 * Used by umi-display.sys and the stand-alone tests. Everything here may run at any IRQL unless noted. */
#pragma once
#include <ntddk.h>
#define UMI_W         1080u
#define UMI_H         2340u
#define UMI_PITCH     4320u
#define UMI_FB_PA     0x9C000000ull
#define UMI_FB_SIZE   0x02400000u
#define MDSS_PA       0x0AE00000ull
#define SMMU_PA       0x15000000ull
#define REG_FLUSH     0x2018u
#define REG_SRC0      0x5014u
#define REG_STRIDE    0x5024u
#define REG_FORMAT    0x5030u
#define REG_UNPACK    0x5034u
#define IOVA_WIN_BASE 0x40000000u /* flip windows: WIN_CNT x 32 MB, 4 KB pages */
#define WIN_SIZE      0x02000000u
#define WIN_CNT       8u
#define WIN_PAGES     (WIN_SIZE >> 12)
#define PTE_PAGE      0x643ull /* valid page, AF, outer shareable, EL0/EL1 read-write, MAIR index 0 */
#define PTE_BLOCK     0x641ull

typedef struct {
    volatile UCHAR *Mdss, *Smmu;
    ULONG Cb;
    ULONG64 *Pt;
    ULONG PtPa;
    BOOLEAN On;
    ULONG Old[8];
} UMI_DPU;

static __forceinline ULONG RegR(volatile UCHAR *b, ULONG o)
{
    return READ_REGISTER_ULONG((PULONG)(b + o));
}

static __forceinline VOID RegW(volatile UCHAR *b, ULONG o, ULONG v)
{
    WRITE_REGISTER_ULONG((PULONG)(b + o), v);
}

#define CBR(d, o) ((128u + (d)->Cb) * 0x1000u + (o))
/* Table layout (one contiguous, uncached block): L1 page, 4 L2 pages, then WIN_CNT*16 L3 pages for the windows. */
#define PT_BYTES  ((5u + WIN_CNT * 16u) << 12)

static __forceinline ULONG64 *WinPte(UMI_DPU *d, ULONG w)
{
    return d->Pt + 512u * (5u + w * 16u);
}

static BOOLEAN DpuSync(UMI_DPU *d)
{
    RegW(d->Smmu, CBR(d, 0x7F0), 0);
    for (ULONG i = 0; i < 1000; ++i) {
        if (!(RegR(d->Smmu, CBR(d, 0x7F4)) & 1))
            return TRUE;
        KeStallExecutionProcessor(1);
    }
    return FALSE;
}

static BOOLEAN DpuTlbFlush(UMI_DPU *d)
{
    __dsb(_ARM64_BARRIER_SY);
    RegW(d->Smmu, CBR(d, 0x618), 0);
    return DpuSync(d);
}

/* PASSIVE_LEVEL. Checks the hardware is in the state UEFI leaves it in; maps nothing for writing until it is. */
static NTSTATUS DpuOpen(UMI_DPU *d)
{
    PHYSICAL_ADDRESS a, lo, hi, z;
    ULONG i;
    RtlZeroMemory(d, sizeof *d);
    a.QuadPart = MDSS_PA;
    d->Mdss = MmMapIoSpaceEx(a, 0x85000, PAGE_READWRITE | PAGE_NOCACHE);
    a.QuadPart = SMMU_PA;
    d->Smmu = MmMapIoSpaceEx(a, 0x100000, PAGE_READWRITE | PAGE_NOCACHE);
    if (!d->Mdss || !d->Smmu)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (RegR(d->Mdss, 0) != 0x60000000)
        return STATUS_NOT_SUPPORTED;
    for (i = 0; i < 87; ++i)
        if ((RegR(d->Smmu, 0x800 + 4 * i) & 0x80007FFF) == 0x80000820)
            break;
    if (i == 87 || (RegR(d->Smmu, 0xC00 + 4 * i) & 0x30000))
        return STATUS_NOT_FOUND;
    d->Cb = RegR(d->Smmu, 0xC00 + 4 * i) & 0xFF;
    lo.QuadPart = 0x80000000;
    hi.QuadPart = 0xFFFFFFFF;
    z.QuadPart = 0;
    d->Pt = MmAllocateContiguousMemorySpecifyCache(PT_BYTES, lo, hi, z, MmNonCached);
    if (!d->Pt)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(d->Pt, PT_BYTES);
    d->PtPa = (ULONG)MmGetPhysicalAddress(d->Pt).QuadPart;
    for (i = 0; i < 4; ++i)
        d->Pt[i] = (d->PtPa + ((1 + i) << 12)) | 3;
    ULONG64 *l2 = d->Pt + 512; /* 2048 entries of 2 MB = 4 GB */
    for (i = 1024; i < 2048; ++i)
        l2[i] = ((ULONG64)i << 21) | PTE_BLOCK; /* RAM 2..4 GB one-to-one: UEFI framebuffer, DSI command buffers */
    for (i = 0; i < WIN_CNT * 16; ++i)
        l2[(IOVA_WIN_BASE >> 21) + i] = (d->PtPa + ((5 + i) << 12)) | 3;
    return STATUS_SUCCESS;
}

static NTSTATUS DpuMmuOn(UMI_DPU *d)
{
    static const ULONG r[8] = {0x0, 0x10, 0x20, 0x24, 0x30, 0x38, 0x3C, 0x58};
    for (ULONG i = 0; i < 8; ++i)
        d->Old[i] = RegR(d->Smmu, CBR(d, r[i]));
    if (d->Old[0] & 1)
        return STATUS_DEVICE_BUSY; /* somebody already uses this bank */
    RegW(d->Smmu, 0x1800 + 4 * d->Cb, 1);
    RegW(d->Smmu, 0x1000 + 4 * d->Cb, 0x1F000); /* AArch64 stage 1, as the other banks */
    RegW(d->Smmu, CBR(d, 0x10), (7u << 15) | 1u);
    RegW(d->Smmu, CBR(d, 0x30), 0x80802020u); /* 36-bit PA; T0SZ 32, uncached walks, no TTBR1 */
    RegW(d->Smmu, CBR(d, 0x20), d->PtPa);
    RegW(d->Smmu, CBR(d, 0x24), 0);
    RegW(d->Smmu, CBR(d, 0x28), 0);
    RegW(d->Smmu, CBR(d, 0x2C), 0);
    RegW(d->Smmu, CBR(d, 0x38), 0x44u);
    RegW(d->Smmu, CBR(d, 0x3C), 0);
    RegW(d->Smmu, CBR(d, 0x58), RegR(d->Smmu, CBR(d, 0x58)));
    if (!DpuTlbFlush(d))
        return STATUS_IO_TIMEOUT;
    RegW(d->Smmu, CBR(d, 0), 0x127u);
    __dsb(_ARM64_BARRIER_SY);
    d->On = TRUE;
    return STATUS_SUCCESS;
} /* HUPCF CFRE AFE TRE M */

static VOID DpuMmuOff(UMI_DPU *d)
{
    if (d->On) {
        RegW(d->Smmu, CBR(d, 0), d->Old[0] & ~1u);
        __dsb(_ARM64_BARRIER_SY);
        DpuTlbFlush(d);
        d->On = FALSE;
    }
}

/* byte order of the picture (SSPP_SRC_UNPACK_PATTERN): the firmware set BGRA; for RGBA red (2) and blue (1) change
 * places. Written before the flush, so it changes together with the address */
#define REG_UNPACK 0x5034u
static ULONG g_Unpack;
static volatile LONG g_Rgba;
static volatile LONG g_Pq;  /* the picture to show is HDR10 (PQ, BT.2020) */
static volatile LONG g_Ten; /* and it has 10 bits per colour */
static LONG g_PqNow, g_TenNow;
#include "hdr.h"

static VOID DpuOrder(UMI_DPU *d)
{
    ULONG u = g_Unpack, i, b, o = 0;
    if (!u) {
        u = RegR(d->Mdss, REG_UNPACK);
        if (!u)
            return;
        g_Unpack = u;
    }
    if (g_Rgba) {
        for (i = 0; i < 32; i += 8) {
            b = u >> i & 0xFF;
            o |= (b == 1 ? 2 : b == 2 ? 1 : b) << i;
        }
        u = o;
    }
    if (RegR(d->Mdss, REG_UNPACK) != u)
        RegW(d->Mdss, REG_UNPACK, u);
}

static VOID DpuFlip(UMI_DPU *d, ULONG addr, ULONG stride)
{
    ULONG flush = 1;
    DpuOrder(d);
    LONG pq = g_Pq, ten = g_Ten;
    if (ten != g_TenNow) {
        ULONG f = RegR(d->Mdss, REG_FORMAT);
        RegW(d->Mdss, REG_FORMAT, ten ? f | (1u << 14) : f & ~(1u << 14)); /* 10 bits per colour */
        g_TenNow = ten;
    }
    if (pq != g_PqNow) {
        DspHdr(d->Mdss, pq != 0);
        g_PqNow = pq;
        flush |= FLUSH_DSPP;
    }
    RegW(d->Mdss, REG_SRC0, addr);
    RegW(d->Mdss, REG_STRIDE, stride);
    __dsb(_ARM64_BARRIER_SY);
    RegW(d->Mdss, REG_FLUSH, flush);
}

static __forceinline BOOLEAN DpuLatched(UMI_DPU *d)
{
    return !(RegR(d->Mdss, REG_FLUSH) & 1);
}

static VOID DpuClose(UMI_DPU *d)
{
    if (d->Pt && !d->On)
        MmFreeContiguousMemory(d->Pt);
    if (d->Mdss)
        MmUnmapIoSpace((PVOID)d->Mdss, 0x85000);
    if (d->Smmu)
        MmUnmapIoSpace((PVOID)d->Smmu, 0x100000);
}
