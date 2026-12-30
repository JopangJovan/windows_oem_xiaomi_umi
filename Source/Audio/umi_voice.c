/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Xiaomi Mi 10 (UMI) phone call sound.
 *
 * During a call the modem and the sound DSP exchange the voice packets on their own through a block of memory that both
 * can reach (the "mailbox"). This side
 *   - gives the DSP the addresses of that block; the modem asks the DSP for them
 *   - carries the IPC router messages between both chips, together with the modem driver (qcipcmux): the modem controls
 *     the DSP's voice services through them
 *   - connects speaker and microphone to the call when the modem driver reports one
 * Both drivers meet at the callback object \Callback\UmiIpcRouter. Argument 1 says what argument 2 is (enum below).
 * Command layouts and order: Xiaomi kernel, techpack/audio/dsp/{voice_mhi,q6voice}.c. */
#include "umi_hw.h"

enum {
    ROUTER_FROM_DSP = 1, /* ROUTER_MSG */
    ROUTER_TO_DSP = 2,   /* ROUTER_MSG */
    ROUTER_DSP_UP = 3,   /* from here: the channel is open */
    ROUTER_HOST_UP = 4,  /* from the modem driver: it is there and wants to hear ROUTER_DSP_UP */
    ROUTER_CALL = 5,     /* from the modem driver: 1 = a call needs sound, 0 = none */
    ROUTER_WHO = 6,      /* from here: asks the modem driver for ROUTER_HOST_UP */
};

typedef struct {
    u32 length;
    const u8 *data;
} ROUTER_MSG;

typedef struct {
    LIST_ENTRY link;
    u32 length;
    u8 data[1];
} PACKET;

#define SVC_MVM 9u
#define SVC_CVS 10u
#define SVC_CVP 11u
#define PORT_US 1u /* our side of the sessions */

#define APR_RESULT          0x000110E8u
#define CMD_VERSION         0x00011378u
#define CMD_SET_MAILBOX     0x0001333Bu
#define CMD_MVM_CREATE      0x000110FFu
#define CMD_CVS_CREATE      0x00011140u
#define CMD_CVP_CREATE_V3   0x00013169u
#define CMD_DUAL_CONTROL    0x00011327u
#define CMD_SET_PARAM_V2    0x0001133Du
#define CMD_SET_PARAM_V3    0x00013245u
#define CMD_TOPOLOGY_COMMIT 0x00013198u
#define CMD_CVP_ENABLE      0x000100C6u
#define CMD_CVP_DISABLE     0x000110E1u
#define CMD_ATTACH_VOCPROC  0x0001123Eu
#define CMD_DETACH_VOCPROC  0x0001123Fu
#define CMD_START_VOICE     0x00011190u
#define CMD_STOP_VOICE      0x00011192u
#define CMD_MUTE            0x0001138Bu
#define CMD_DESTROY         0x0001003Cu
#define MODULE_CVD          0x0001316Eu
#define MODULE_MFC          0x00010912u
#define PARAM_MFC_OUTPUT    0x00010913u
#define TOPOLOGY_NONE       0x00010F70u
#define TOPOLOGY_TX_ECNS    0x00010F71u /* one microphone, echo and noise removed (this firmware refuses 0x10F89) */
#define TOPOLOGY_RX_DEFAULT 0x00010F77u

#define PORT_SPEAKER  0x1004u
#define PORT_MIC      0xB037u
#define RATE          48000u
#define MAILBOX_BYTES 0x20000u
#define DSP_STREAM    (1ULL << 32)
#define CHANNELS      32u

static const char g_session[20] = "11C05000"; /* first SIM */

static KSPIN_LOCK g_lock;
static LIST_ENTRY g_up, g_down; /* DSP -> modem driver, modem driver -> DSP */
static u32 g_up_count, g_down_count;
static KEVENT g_router_ev, g_call_ev;
static volatile LONG g_stop, g_host, g_call, g_say_up, g_lost;
static PETHREAD g_router_thread, g_call_thread;
static PCALLBACK_OBJECT g_cb;
static PVOID g_cb_reg;
static BOOLEAN g_ready;
static u8 *g_mailbox;
static u16 g_mvm, g_cvs, g_cvp;
static BOOLEAN g_enabled, g_attached, g_started;
static volatile LONG g_mute, g_loud, g_active; /* the first two: asked for by the call window */
static u16 g_out = UMI_PORT_EAR;               /* where the other side is heard */

/* ---- messages that nobody waited for (shown by the call thread) ---- */
static struct {
    u32 service, port, opcode, length, word[2];
} g_event[16];

static volatile LONG g_events;
static LONG g_events_shown;

void umi_voice_event(u8 service, u16 port, u32 opcode, const u32 *payload, u32 length)
{
    if (!g_ready || service < SVC_MVM || service > SVC_CVP)
        return;
    LONG n = (InterlockedIncrement(&g_events) - 1) & 15;
    g_event[n].service = service;
    g_event[n].port = port;
    g_event[n].opcode = opcode;
    g_event[n].length = length;
    g_event[n].word[0] = payload[0];
    g_event[n].word[1] = payload[1];
}

static void show_events(void)
{
    if (g_events - g_events_shown > 16)
        g_events_shown = g_events - 16;
    for (; g_events_shown < g_events; g_events_shown++) {
        LONG n = g_events_shown & 15;
        umi_log("voice: event service %u port %x opcode %x length %u: %x %x\n", g_event[n].service, g_event[n].port,
                g_event[n].opcode, g_event[n].length, g_event[n].word[0], g_event[n].word[1]);
    }
}

/* ---- router ---- */
static void put(LIST_ENTRY *list, u32 *count, const u8 *data, u32 length)
{
    PACKET *p = NULL;
    KIRQL irql;
    if (length <= 0x2000u)
        p = (PACKET *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(PACKET) + length, UMI_TAG);
    if (!p) {
        InterlockedIncrement(&g_lost);
        return;
    }
    p->length = length;
    RtlCopyMemory(p->data, data, length);
    KeAcquireSpinLock(&g_lock, &irql);
    if (*count < 512u) {
        InsertTailList(list, &p->link);
        ++*count;
        p = NULL;
    }
    KeReleaseSpinLock(&g_lock, irql);
    if (p) {
        ExFreePoolWithTag(p, UMI_TAG);
        InterlockedIncrement(&g_lost);
    }
    KeSetEvent(&g_router_ev, IO_NO_INCREMENT, FALSE);
}

static PACKET *take(LIST_ENTRY *list, u32 *count)
{
    PACKET *p = NULL;
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    if (!IsListEmpty(list)) {
        p = CONTAINING_RECORD(RemoveHeadList(list), PACKET, link);
        --*count;
    }
    KeReleaseSpinLock(&g_lock, irql);
    return p;
}

static void from_dsp(const u8 *data, u32 length)
{
    put(&g_up, &g_up_count, data, length);
}

static void on_callback(PVOID context, PVOID what, PVOID arg)
{
    UNREFERENCED_PARAMETER(context);
    switch ((ULONG_PTR)what) {
    case ROUTER_TO_DSP:
        put(&g_down, &g_down_count, ((ROUTER_MSG *)arg)->data, ((ROUTER_MSG *)arg)->length);
        break;
    case ROUTER_HOST_UP:
        InterlockedExchange(&g_say_up, 1);
        InterlockedExchange(&g_host, 1);
        KeSetEvent(&g_router_ev, IO_NO_INCREMENT, FALSE);
        break;
    case ROUTER_CALL:
        InterlockedExchange(&g_call, arg ? 1 : 0);
        KeSetEvent(&g_call_ev, IO_NO_INCREMENT, FALSE);
        break;
    }
}

static void RouterThread(PVOID context)
{
    BOOLEAN up = FALSE;
    PACKET *p;
    UNREFERENCED_PARAMETER(context);
    while (!g_stop) {
        LARGE_INTEGER to;
        /* the DSP's doorbell has no interrupt here, so its queue is looked at regularly */
        to.QuadPart = -(LONGLONG)(!g_host ? 1000 : g_call ? 5 : 20) * 10000LL;
        KeWaitForSingleObject(&g_router_ev, Executive, KernelMode, FALSE, &to);
        umi_adsp_pump();
        if (up != umi_adsp_router_up()) {
            up = !up;
            umi_log("voice: router channel of the DSP %s\n", up ? "open" : "closed");
            InterlockedExchange(&g_say_up, 1);
        }
        if (up && g_host && InterlockedExchange(&g_say_up, 0))
            ExNotifyCallback(g_cb, (PVOID)ROUTER_DSP_UP, NULL);
        while (g_host && (p = take(&g_up, &g_up_count)) != NULL) {
            ROUTER_MSG m = {p->length, p->data};
            ExNotifyCallback(g_cb, (PVOID)ROUTER_FROM_DSP, &m);
            ExFreePoolWithTag(p, UMI_TAG);
        }
        while (!g_stop && (p = take(&g_down, &g_down_count)) != NULL) {
            if (!umi_adsp_router_send(p->data, p->length))
                umi_log("voice: router message of %u bytes lost (%d so far)\n", p->length,
                        (int)InterlockedIncrement(&g_lost));
            ExFreePoolWithTag(p, UMI_TAG);
        }
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---- voice commands ---- */
static BOOLEAN cmd(const char *what, u8 service, u16 port, u32 opcode, const void *payload, u32 length, u16 *handle)
{
    UMI_APR_ANSWER a;
    if (!umi_adsp_apr_to(service, PORT_US, port, 0, opcode, payload, length, 1000, &a)) {
        umi_log("voice: %s: no answer\n", what);
        return FALSE;
    }
    if (opcode == CMD_VERSION && a.opcode != APR_RESULT) {
        ((char *)a.words)[sizeof(a.words) - 1] = 0;
        umi_log("voice: DSP voice version %s\n", (char *)a.words);
        return TRUE;
    }
    BOOLEAN ok = a.opcode == APR_RESULT && a.words[0] == opcode && a.words[1] == 0;
    umi_log("voice: %s %s (answer %x: %x %x, handle %x)\n", what, ok ? "ok" : "REFUSED", a.opcode, a.words[0],
            a.words[1], a.from_port);
    if (ok && handle)
        *handle = a.from_port;
    return ok;
}

#pragma pack(push, 1)

static BOOLEAN cvp_create(u32 tx_topology, u32 rx_topology)
{
    struct {
        u16 direction, tx_port;
        u32 tx_topology;
        u16 rx_port;
        u32 rx_topology, profile, mode;
        u16 echo_port;
        char name[20];
    } c = {2, PORT_MIC, tx_topology, g_out, rx_topology, 0x0001135Eu, 0x00010F7Cu, 0xFFFFu, {0}};

    return cmd("vocproc create", SVC_CVP, 0, CMD_CVP_CREATE_V3, &c, sizeof(c), &g_cvp);
}

/* 0 speaker, 1 microphone, 2 echo reference (= speaker) */
static void cvp_format(u32 which)
{
    u32 channels = which == 1 || g_out == UMI_PORT_EAR ? 1u : 2u;
    static const u32 channel_param[3] = {0x1328Fu, 0x1328Eu, 0x13290u}, media_param[2] = {0x13254u, 0x13253u};

    struct {
        u32 handle;
        u64 address;
        u32 length, module, param;
        u16 size, reserved;
        u32 channels, bits;
        u8 map[CHANNELS];
    } c = {0, 0, 12 + 8 + CHANNELS, MODULE_CVD, channel_param[which], 8 + CHANNELS, 0, channels, 16, {0}};

    struct {
        u32 handle;
        u64 address;
        u32 length, module;
        u16 instance, reserved;
        u32 param, size, port;
        u16 channels, bits;
        u32 rate;
        u8 map[CHANNELS];
    } m = {0,
           0,
           16 + 12 + CHANNELS,
           MODULE_CVD,
           0,
           0,
           which < 2 ? media_param[which] : 0,
           12 + CHANNELS,
           which == 1 ? PORT_MIC : g_out,
           (u16)channels,
           16,
           RATE,
           {0}};

    c.map[0] = m.map[0] = 1; /* one channel; left, right */
    c.map[1] = m.map[1] = channels == 1 ? 0 : 2;
    cmd(which == 1 ? "microphone channels" : "speaker channels", SVC_CVP, g_cvp, CMD_SET_PARAM_V2, &c, sizeof(c), NULL);
    if (which < 2)
        cmd(which ? "microphone format" : "speaker format", SVC_CVP, g_cvp, CMD_SET_PARAM_V3, &m, sizeof(m), NULL);
}

/* the call has one channel, the speaker port two, the earpiece one */
static void cvp_output(void)
{
    struct {
        u32 handle;
        u64 address;
        u32 length, module, param;
        u16 size, reserved;
        u32 rate;
        u16 bits, channels, map[CHANNELS];
    } c = {0, 0, 12 + 8 + 2 * CHANNELS, MODULE_MFC, PARAM_MFC_OUTPUT, 8 + 2 * CHANNELS, 0, RATE, 16, 2, {1, 2}};

    if (g_out == UMI_PORT_EAR) {
        c.channels = 1;
        c.map[1] = 0;
    }

    cmd("speaker output", SVC_CVP, g_cvp, CMD_SET_PARAM_V2, &c, sizeof(c), NULL);
}

static BOOLEAN set_mailbox(void)
{
    PHYSICAL_ADDRESS low = {0}, high, bound = {0};
    if (!g_mailbox) {
        high.QuadPart = 0xFFFFFFFFLL;
        g_mailbox = (u8 *)MmAllocateContiguousMemorySpecifyCache(MAILBOX_BYTES, low, high, bound, MmNonCached);
        if (!g_mailbox)
            return FALSE;
        RtlZeroMemory(g_mailbox, MAILBOX_BYTES);
        umi_dsb();
    }
    u64 pa = (u64)MmGetPhysicalAddress(g_mailbox).QuadPart;

    struct {
        u64 dsp, pcie;
        u32 size;
    } c = {pa | DSP_STREAM, pa, MAILBOX_BYTES};

    return cmd("mailbox", SVC_MVM, 0, CMD_SET_MAILBOX, &c, sizeof(c), NULL);
}

#pragma pack(pop)

static void cvp_destroy(void)
{
    if (g_cvp)
        cmd("vocproc destroy", SVC_CVP, g_cvp, CMD_DESTROY, NULL, 0, NULL);
    g_cvp = 0;
}

static BOOLEAN cvp_ready(u32 tx_topology, u32 rx_topology)
{
    umi_log("voice: sound processing %x / %x\n", tx_topology, rx_topology);
    if (!cvp_create(tx_topology, rx_topology))
        return FALSE;
    cvp_format(0);
    cvp_format(1);
    cvp_format(2);
    if (cmd("topology commit", SVC_CVP, g_cvp, CMD_TOPOLOGY_COMMIT, NULL, 0, NULL))
        return TRUE;
    cvp_destroy();
    return FALSE;
}

static void path_stop(void)
{
    /* only what was done is undone: a detach of a vocproc that is not attached hangs the DSP */
    if (g_started)
        cmd("stop", SVC_MVM, g_mvm, CMD_STOP_VOICE, NULL, 0, NULL);
    if (g_attached)
        cmd("vocproc detach", SVC_MVM, g_mvm, CMD_DETACH_VOCPROC, &g_cvp, 2, NULL);
    if (g_enabled)
        cmd("vocproc disable", SVC_CVP, g_cvp, CMD_CVP_DISABLE, NULL, 0, NULL);
    g_started = g_attached = g_enabled = FALSE;
    cvp_destroy();
}

static void call_stop(void)
{
    path_stop();
    if (g_cvs)
        cmd("stream destroy", SVC_CVS, g_cvs, CMD_DESTROY, NULL, 0, NULL);
    if (g_mvm)
        cmd("manager destroy", SVC_MVM, g_mvm, CMD_DESTROY, NULL, 0, NULL);
    g_cvs = g_mvm = 0;
    umi_mic_bottom(FALSE);
    umi_mic_voice(FALSE);
    umi_sound_voice(FALSE);
    umi_ear_voice(FALSE);
    g_mute = g_loud = g_active = 0; /* the next call starts on the earpiece, not muted */
}

/* our microphone in the call */
static void send_mute(BOOLEAN on)
{
    u16 c[3] = {0, on ? 1 : 0, 0}; /* direction 0 = to the other side, state, at once */
    cmd(on ? "mute" : "unmute", SVC_CVS, g_cvs, CMD_MUTE, c, sizeof(c), NULL);
}

/* turns on the wanted output, falls back to the loudspeaker */
static BOOLEAN output_start(BOOLEAN loud)
{
    if (!loud) {
        umi_sound_voice(FALSE);
        g_out = UMI_PORT_EAR;
        if (umi_ear_voice(TRUE)) {
            umi_ear_volume(umi_sound_attenuation());
            umi_mic_bottom(TRUE);
            return TRUE;
        }
        umi_log("voice: earpiece not there\n");
    }
    umi_ear_voice(FALSE);
    umi_mic_bottom(FALSE);
    g_out = PORT_SPEAKER;
    return umi_sound_voice(TRUE);
}

void umi_voice_set(u32 what, BOOLEAN on)
{
    if (!g_ready || !g_call)
        return;
    InterlockedExchange(what == UMI_CALL_MUTE ? &g_mute : &g_loud, on ? 1 : 0);
    KeSetEvent(&g_call_ev, IO_NO_INCREMENT, FALSE);
}

BOOLEAN umi_voice_get(u32 what)
{
    return (what == UMI_CALL_MUTE ? g_mute : what == UMI_CALL_LOUDSPEAKER ? g_loud : g_active) != 0;
}

#ifdef UMI_VOICE_TEST
/* only for tests: the key Services\\UmiAudio\\NoEchoRemoval turns it off, also during a call */
static BOOLEAN echo_removal(void)
{
    return !NT_SUCCESS(RtlCheckRegistryKey(RTL_REGISTRY_SERVICES, L"UmiAudio\\NoEchoRemoval"));
}
#else
#define echo_removal() TRUE
#endif

/* connects speaker and microphone to the open session */
static BOOLEAN path_start(void)
{
    /* without echo removal the other side hears itself; a call without it is better than none */
    if (!(echo_removal() && cvp_ready(TOPOLOGY_TX_ECNS, TOPOLOGY_RX_DEFAULT)) &&
        !cvp_ready(TOPOLOGY_NONE, TOPOLOGY_RX_DEFAULT))
        return FALSE;
    cvp_output();
    g_enabled = cmd("vocproc enable", SVC_CVP, g_cvp, CMD_CVP_ENABLE, NULL, 0, NULL);
    g_attached = g_enabled && cmd("vocproc attach", SVC_MVM, g_mvm, CMD_ATTACH_VOCPROC, &g_cvp, 2, NULL);
    send_mute(g_mute != 0);
    g_started = g_attached && cmd("start", SVC_MVM, g_mvm, CMD_START_VOICE, NULL, 0, NULL);
    if (!g_started)
        path_stop();
    return g_started;
}

/* a call must not stay silent: if the earpiece does not work, the loudspeaker is taken */
static BOOLEAN output_connect(BOOLEAN loud)
{
    BOOLEAN ok = output_start(loud) && path_start();
    if (!ok && g_out == UMI_PORT_EAR)
        ok = output_start(TRUE) && path_start();
    umi_log("voice: call sound over %s: %s\n", g_out == UMI_PORT_EAR ? "the earpiece" : "the loudspeaker",
            ok ? "ok" : "FAILED");
    return ok;
}

static BOOLEAN call_start(void)
{
    u8 yes = 1;
    BOOLEAN mic = umi_mic_voice(TRUE);
    umi_log("voice: call sound starts (microphone %u)\n", mic);
    if (!cmd("manager create", SVC_MVM, 0, CMD_MVM_CREATE, g_session, sizeof(g_session), &g_mvm) ||
        !cmd("stream create", SVC_CVS, 0, CMD_CVS_CREATE, g_session, sizeof(g_session), &g_cvs) ||
        !cmd("dual control", SVC_MVM, g_mvm, CMD_DUAL_CONTROL, &yes, 1, NULL))
        return FALSE;
    return output_connect(g_loud != 0);
}

/* What the two chips wrote so far: only whether and where, never the contents. */
static void show_mailbox(void)
{
    u32 used = 0, first = 0xFFFFFFFFu, last = 0;
    if (!g_mailbox)
        return;
    for (u32 i = 0; i < MAILBOX_BYTES; i += 64)
        for (u32 k = 0; k < 64; k += 4)
            if (*(volatile u32 *)(g_mailbox + i + k)) {
                used++;
                if (first == 0xFFFFFFFFu)
                    first = i;
                last = i;
                break;
            }
    umi_log("voice: mailbox: %u of %u blocks used, %x to %x\n", used, MAILBOX_BYTES / 64, first, last);
}


static void CallThread(PVOID context)
{
    BOOLEAN on = FALSE, mute = FALSE, loud = FALSE;
    u32 ticks = 0;
    UNREFERENCED_PARAMETER(context);
    cmd("version", SVC_MVM, 0, CMD_VERSION, NULL, 0, NULL);
    set_mailbox();
    while (!g_stop) {
        LARGE_INTEGER to;
        to.QuadPart = -(on ? 200 : 2000) * 10000LL;
        KeWaitForSingleObject(&g_call_ev, Executive, KernelMode, FALSE, &to);
        if (g_stop)
            break;
        if (g_call && !on) {
            on = TRUE;
            ticks = 0;
            mute = g_mute != 0;
            loud = g_loud != 0;
            if (call_start())
                g_active = 1;
            else
                call_stop(); /* not tried again during this call */
        } else if (!g_call && on) {
            show_mailbox();
            call_stop();
            on = FALSE;
            umi_log("voice: call sound ended, router messages lost %d\n", g_lost);
        }
        if (on && g_cvp) {
#ifdef UMI_VOICE_TEST
            static BOOLEAN removal = TRUE;
            if (removal != echo_removal()) {
                removal = !removal;
                path_stop();
                output_connect(loud);
            }
#endif
            if (loud != (g_loud != 0)) {
                loud = !loud;
                path_stop();
                mute = g_mute != 0;
                output_connect(loud);
            }
            if (mute != (g_mute != 0)) {
                mute = !mute;
                send_mute(mute);
            }
            if (g_out == UMI_PORT_EAR)
                umi_ear_volume(umi_sound_attenuation());
            else
                umi_sound_voice(TRUE);
            if (++ticks % 25 == 5)
                show_mailbox();
        }
        show_events();
    }
    call_stop();
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static PETHREAD start(PKSTART_ROUTINE routine)
{
    HANDLE h;
    PETHREAD t = NULL;
    if (NT_SUCCESS(PsCreateSystemThread(&h, THREAD_ALL_ACCESS, NULL, NULL, NULL, routine, NULL))) {
        ObReferenceObjectByHandle(h, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&t, NULL);
        ZwClose(h);
    }
    return t;
}

static void finish(PETHREAD *t, KEVENT *ev)
{
    if (!*t)
        return;
    KeSetEvent(ev, IO_NO_INCREMENT, FALSE);
    KeWaitForSingleObject(*t, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(*t);
    *t = NULL;
}

void umi_voice_init(void)
{
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\Callback\\UmiIpcRouter");
    if (g_ready)
        return;
    KeInitializeSpinLock(&g_lock);
    InitializeListHead(&g_up);
    InitializeListHead(&g_down);
    KeInitializeEvent(&g_router_ev, SynchronizationEvent, FALSE);
    KeInitializeEvent(&g_call_ev, SynchronizationEvent, FALSE);
    g_stop = g_host = g_call = g_say_up = 0;
    g_up_count = g_down_count = 0;
    InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
    if (!NT_SUCCESS(ExCreateCallback(&g_cb, &oa, TRUE, TRUE))) {
        umi_log("voice: no callback object\n");
        return;
    }
    g_ready = TRUE;
    umi_adsp_set_router(from_dsp);
    g_cb_reg = ExRegisterCallback(g_cb, on_callback, NULL);
    g_router_thread = start(RouterThread);
    g_call_thread = start(CallThread);
    ExNotifyCallback(g_cb, (PVOID)ROUTER_WHO, NULL); /* the modem driver may have started first */
}

void umi_voice_exit(void)
{
    PACKET *p;
    if (!g_ready)
        return;
    g_ready = FALSE;
    if (g_cb_reg)
        ExUnregisterCallback(g_cb_reg);
    g_cb_reg = NULL;
    InterlockedExchange(&g_stop, 1);
    finish(&g_call_thread, &g_call_ev);
    finish(&g_router_thread, &g_router_ev);
    umi_adsp_set_router(NULL);
    while ((p = take(&g_up, &g_up_count)) != NULL || (p = take(&g_down, &g_down_count)) != NULL)
        ExFreePoolWithTag(p, UMI_TAG);
    ObDereferenceObject(g_cb);
    g_cb = NULL;
    /* the mailbox stays: the DSP and the modem know its address until the next start */
}
