/*
 * qcipcmux - QMUX to IPC router transport filter for an external SDX55 modem.
 *
 * Sits between qcqmux.sys (QMUX frames, top) and the MHI pipe driver (raw packets, bottom). The modem's
 * firmware offers QMI only over IPC router, while qcqmux.sys speaks QMUX, so this filter translates:
 *   - data messages: the QMUX header is swapped for an IPC router header, the QMI message is unchanged
 *   - control service (service 0): answered here from the list of services that the modem announces
 * This is an independent open driver of the UMI project. It is not made or supported by Qualcomm.
 */
#include <ntddk.h>
#include <ntstrsafe.h>
#include <wdf.h>
#include <wdmsec.h>

#define TAG                   'xMpI'
/* private requests between qcqmux.sys and its transport */
#define IOCTL_PIPE_REGISTER   0x22000 /* in: PIPE_EVENTS */
#define IOCTL_PIPE_UNREGISTER 0x22004
#define IOCTL_PIPE_POLL       0x22010 /* information = PIPE_MAX when a packet waits, else 0 */
#define PIPE_MAX              0x2000
#define PIPE_EMPTY            ((NTSTATUS)0xC0000468)

typedef struct {
    PKEVENT Data, Up, Down;
} PIPE_EVENTS;

/* IPC router */
#define R_DATA       1
#define R_HELLO      2
#define R_BYE        3
#define R_NEW_SERVER 4
#define R_DEL_SERVER 5
#define R_DEL_CLIENT 6
#define R_RESUME_TX  7
#define NODE_LOCAL   1u
#define NODE_ANY     0xFFFFFFFFu
#define PORT_CTRL    0xFFFFFFFEu
#pragma pack(push, 1)

typedef struct {
    ULONG Ver, Type, SrcNode, SrcPort, Confirm, Size, DstNode, DstPort;
} HDR1;

typedef struct {
    UCHAR Ver, Type, Flags, OptLen;
    ULONG Size;
    USHORT SrcNode, SrcPort, DstNode, DstPort;
} HDR2;

typedef struct {
    ULONG Cmd, A, B, C, D;
} CTRL; /* server: service, instance, node, port; client: node, port */

#pragma pack(pop)

/* Messages between the modem and the sound DSP (phone calls): the sound driver carries them to and from the DSP. Both
   drivers meet at the callback object \Callback\UmiIpcRouter; argument 1 says what argument 2 is. */
#define DSP_FROM    1 /* DSP_MSG */
#define DSP_TO      2 /* DSP_MSG */
#define DSP_UP      3 /* the DSP's channel is open */
#define DSP_HOST_UP 4 /* from here: asks for DSP_UP */
#define DSP_CALL    5 /* from here: 1 = a call needs sound, 0 = none */
#define DSP_WHO     6 /* asks for DSP_HOST_UP */
#define NODE_DSP    5u
#define SVC_VOICE_CMD 4101u     /* voice commands between modem and DSP */
#define CMD_REGISTER  0x12345678u /* first message of a client; without it the DSP drops all answers */
#ifndef DSP_TRACE
#define DSP_TRACE 0
#endif
#define MAX_DSP     48

typedef struct {
    ULONG Len;
    const void *Data;
} DSP_MSG;

#define MAX_SRV      160
#define MAX_CLI      96
#define PORT_BASE    0x4000u
#define PORT_ALIVE   0x3FFFu /* our own port for the keep-alive request */
#define KEEPALIVE    1       /* off: with it the phone reset 10-20 s after the services came up */
#define KEEPALIVE_MS 2000    /* MhiHost puts the link to sleep after 5000 ms of silence */

typedef struct {
    ULONG Svc, Inst, Node, Port;
} SRV;

typedef struct {
    BOOLEAN Used;
    UCHAR Svc, Cid;
    ULONG Node, Port;
} CLI;

typedef struct {
    LIST_ENTRY Link;
    ULONG Len;
    UCHAR Buf[1];
} PKT;

#define MAX_TFTP 12

typedef struct {
    HANDLE H;
    BOOLEAN Put;
    ULONG Node, Port, Local, Bs, Ws, FirstLen;
    LONGLONG Size, Seek, Done, Last, Time;
    UCHAR First[160];
} TFTP;

/* Service port \\.\QcIpcMux (administrators and the system only): one QMI client per open handle. */
#define MAX_USR            64
#define PORT_USER          0x5000u
#define IOCTL_USR_CONNECT  CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS) /* in: ULONG service \
                                                                                                   */
#define IOCTL_USR_SERVICES CTL_CODE(FILE_DEVICE_UNKNOWN, 0x802, METHOD_BUFFERED, FILE_ANY_ACCESS) /* out: SRV[] */
#define IOCTL_USR_RAW                                     \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x803, METHOD_BUFFERED, \
             FILE_ANY_ACCESS) /* out: ULONG local port; messages then start with ULONG node, port */
#define IOCTL_USR_ANNOUNCE                                \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x804, METHOD_BUFFERED, \
             FILE_ANY_ACCESS) /* in: ULONG service, instance: offer it to the modem */

#define IOCTL_USR_EVENT                                   \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x805, METHOD_BUFFERED, \
             FILE_ANY_ACCESS) /* in: HANDLE of an event that is set for every message (drivers only) */

/* IPC router port \\.\IPC: the interface that Qualcomm's own IPC router driver gives to programs (qsocketipcrum.dll,
   WMRil.dll). One router port per open handle; messages start with ULONG node, port. */
#define IOCTL_IPC_EVENT    0x122000 /* out: IPC_EVT, waits */
#define IOCTL_IPC_LOOKUP   0x122008 /* in: ULONG service, instance, mask, max; out: ULONG found, copied, SRV[max] */
#define IOCTL_IPC_RESUME   0x12200C /* in: ULONG node, port */
#define IOCTL_IPC_CONFIRM  0x122010 /* in: ULONG node, port */
#define IOCTL_IPC_WAIT_RX  0x122017 /* waits; information = size of the next message */
#define IOCTL_IPC_WAIT_EVT 0x12201B /* waits; information = size of the next event */
#define IOCTL_IPC_OPEN     0x12201F
#define IOCTL_IPC_CLOSE    0x122023
#define IPC_EVT_SERVER     1
#define IPC_EVT_SERVER_OUT 2
#ifndef IPC_LOG
#define IPC_LOG 1 /* message numbers and sizes of this port */
#endif

typedef struct {
    ULONG Type;
    SRV Srv;
} IPC_EVT;

typedef struct {
    PKEVENT Event;
    BOOLEAN Used, Bound, Raw, Offer, Ipc;
    ULONG Local, Inst;
    ULONG Svc, Node, Port, Count;
    LIST_ENTRY Rx;
    LIST_ENTRY Evt; /* IPC_EVT, only with Ipc */
    ULONG EvtCount;
    WDFFILEOBJECT File;
} USR;

typedef struct {
    WDFDEVICE Dev;
    WDFIOTARGET Low;
    WDFWAITLOCK Lock; /* everything below */
    PIPE_EVENTS Top;
    BOOLEAN TopSet, TopUp;
    LIST_ENTRY Rx;
    ULONG RxCount;
    LIST_ENTRY Ctl; /* control replies, handed over by the worker a little later */
    SRV Srv[MAX_SRV];
    ULONG SrvCount;
    CLI Cli[MAX_CLI];
    USR Usr[MAX_USR];
    TFTP Fs[MAX_TFTP];
    UCHAR *FsBuf;
    ULONG FsPort;
    BOOLEAN FsOffered, FsMain;
    BOOLEAN PipeUp, Hello, Ready;
    volatile BOOLEAN Quiet; /* the device is losing its power: nothing may be sent to the modem any more */
    LONGLONG UpTime, LastSrv, LastHello, LastAlive;
    ULONG Alive, Answers, Online;
    UCHAR Mode;
    /* thread */
    KEVENT EvData, EvUp, EvDown, EvStop, EvCtl;
    PKTHREAD Thread;
    UCHAR *RxBuf;
    HANDLE Log;
    ULONG LogLines;
    /* state of the PCIe port and the modem pins */
    volatile UCHAR *Gcc, *GccVote, *GccRef, *Parf, *PinErr, *PinStat, *PinApStat, *PinPerst, *PinClkreq, *PinWake,
        *Smmu, *Route, *Rc;
    ULONG LockFail; /* refused "set engine lock" answers */
    KEVENT EvWatchStop;
    PKTHREAD WatchThread;
    ULONG Refused;
    /* sound DSP */
    PCALLBACK_OBJECT DspCb;
    PVOID DspReg;
    BOOLEAN DspUp, Call;
    SRV Dsp[MAX_DSP]; /* its services */
    ULONG DspCount, ToDsp, ToModem;
    ULONG VoiceNode, VoicePort; /* the modem's address that the DSP's voice command service knows */
} CTX;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(CTX, GetCtx);

#ifndef TRACE
#define TRACE 0 /* 1 = every message (number and size) and the port state every 10 s */
#endif

static LONGLONG NowMs(void)
{
    return (LONGLONG)(KeQueryInterruptTime() / 10000);
}

/* Log: message numbers and sizes only, never message contents (they can hold identities). */
static void Log(CTX *c, const char *fmt, ...)
{
    char b[260];
    size_t n;
    va_list a;
    IO_STATUS_BLOCK io;
    LONGLONG t = NowMs();
    if (!c->Log || c->LogLines >= 20000)
        return;
    c->LogLines++;
    RtlStringCbPrintfA(b, sizeof b, "%8lld ", t);
    RtlStringCbLengthA(b, sizeof b, &n);
    va_start(a, fmt);
    RtlStringCbVPrintfA(b + n, sizeof b - n - 2, fmt, a);
    va_end(a);
    RtlStringCbCatA(b, sizeof b, "\r\n");
    RtlStringCbLengthA(b, sizeof b, &n);
    ZwWriteFile(c->Log, NULL, NULL, NULL, &io, b, (ULONG)n, NULL, NULL);
}

/* Location service: bytes of start, stop, status, engine state and engine lock messages only. Every other message can
   hold a position (also the ones Windows sends: 0x0047, 0x0063) and is never written. A position report shows only the
   numbers and sizes of its fields. */
static void LogShort(CTX *c, const char *dir, const UCHAR *p, ULONG n)
{
    if (!TRACE)
        return;
    char h[3 * 60 + 1];
    ULONG k, o, m;
    static const char x[] = "0123456789abcdef";
    static ULONG reports;
    if (n < 7)
        return;
    m = p[3] | p[4] << 8;
    if (m == 0x24 && n > 18) {
        if (reports++ % 15)
            return;
        for (k = 7, o = 0; k + 3 <= n && o + 6 < sizeof h; k += 3 + (p[k + 1] | p[k + 2] << 8)) {
            h[o++] = x[p[k] >> 4];
            h[o++] = x[p[k] & 15];
            h[o++] = ':';
            h[o++] = x[p[k + 1] >> 4];
            h[o++] = x[p[k + 1] & 15];
            h[o++] = ' ';
        }
        h[o] = 0;
        Log(c, "  report fields %s", h);
        return;
    }
    if (n > 60 || (m != 0x22 && m != 0x23 && m != 0x24 && m != 0x2C && m != 0x3A && m != 0x3B))
        return;
    for (k = 0; k < n; k++) {
        h[3 * k] = x[p[k] >> 4];
        h[3 * k + 1] = x[p[k] & 15];
        h[3 * k + 2] = ' ';
    }
    h[3 * n] = 0;
    Log(c, "  %s %s", dir, h);
}

/* ---- port watch: a transfer over a port without clock, power or link freezes the processor core for good ---- */
typedef struct {
    ULONG Power, Clocks, Votes, Ref, Link, Pm, Pins;
} PORT;

static volatile UCHAR *Map(ULONGLONG pa)
{
    PHYSICAL_ADDRESS p;
    p.QuadPart = pa;
    return MmMapIoSpace(p, PAGE_SIZE, MmNonCached);
}

static ULONG Rd(volatile UCHAR *b, ULONG o)
{
    return b ? READ_REGISTER_ULONG((volatile ULONG *)(b + o)) : 0xEEEEEEEE;
}

static void PortMap(CTX *c)
{
    if (c->Gcc)
        return;
    c->Gcc = Map(0x106000);
    c->GccVote = Map(0x152000);
    c->GccRef = Map(0x18C000);
    c->Parf = Map(0x1C10000);
    c->PinErr = Map(0xF501000);
    c->PinStat = Map(0xF503000);
    c->PinApStat = Map(0xF538000);
    c->PinPerst = Map(0xF555000);
    c->PinClkreq = Map(0xF556000);
    c->PinWake = Map(0xF557000);
    c->Smmu = Map(0x15000000);
    c->Route = Map(0x1C12000);
    c->Rc = Map(0x64000000);
}

static void PortUnmap(CTX *c)
{
    volatile UCHAR **p[] = {&c->Gcc,      &c->GccVote,   &c->GccRef,  &c->Parf, &c->PinErr, &c->PinStat, &c->PinApStat,
                            &c->PinPerst, &c->PinClkreq, &c->PinWake, &c->Smmu, &c->Route,  &c->Rc};
    for (ULONG i = 0; i < ARRAYSIZE(p); i++)
        if (*p[i]) {
            MmUnmapIoSpace((PVOID)*p[i], PAGE_SIZE);
            *p[i] = NULL;
        }
}

/* TRUE = a transfer can be answered. The port's own registers are read only while its clocks run. */
static BOOLEAN PortRead(CTX *c, PORT *s)
{
    static const USHORT gate[] = {0x10, 0x14, 0x1C, 0x24, 0x28};
    ULONG i, st;
    RtlZeroMemory(s, sizeof *s);
    s->Power = Rd(c->Gcc, 4);
    for (i = 0; i < ARRAYSIZE(gate); i++)
        if (Rd(c->Gcc, gate[i]) & 0x80000000)
            s->Clocks |= 1u << i; /* 1 = stopped */
    s->Votes = Rd(c->GccVote, 0x10);
    s->Ref = Rd(c->GccRef, 0xC);
    s->Pins = (Rd(c->PinStat, 4) & 1) << 20 | (Rd(c->PinErr, 4) & 1) << 16 | (Rd(c->PinApStat, 4) >> 1 & 1) << 12 |
              (Rd(c->PinPerst, 4) >> 1 & 1) << 8 | (Rd(c->PinClkreq, 4) & 1) << 4 | (Rd(c->PinWake, 4) & 1);
    if (!(s->Power & 0x80000000) || s->Clocks)
        return FALSE;
    st = Rd(c->Parf, 0x1B0);
    s->Link = st;
    s->Pm = Rd(c->Parf, 0x24);
    st &= 0x3F;
    return st >= 0x0D && st <= 0x14 && !(s->Pins & 0x10000) && (s->Pins & 0x100000);
}

static void PortLog(CTX *c, const char *why, const PORT *s, BOOLEAN ok)
{
    Log(c, "port %s: %s power %08x stopped %02x votes %08x ref %08x link %08x pm %08x pins %06x", why,
        ok ? "good" : "BAD", s->Power, s->Clocks, s->Votes, s->Ref, s->Link, s->Pm, s->Pins);
}

/* Address translation of the port (requester 0x100 = stream 0x1D01) and its recorded faults. */
static void SmmuLog(CTX *c)
{
    ULONG i, n = Rd(c->Smmu, 0x20) & 0xFF, id1 = Rd(c->Smmu, 0x24), smr = 0, s2 = 0, cb;
    volatile UCHAR *p;
    for (i = 0; i < n && i < 128; i++) {
        ULONG v = Rd(c->Smmu, 0x800 + 4 * i);
        if ((v & 0x80000000) && !((v ^ 0x1D01) & 0x7FFF & ~(v >> 16))) {
            smr = v;
            s2 = Rd(c->Smmu, 0xC00 + 4 * i);
            break;
        }
    }
    Log(c, "smmu: entry %u %08x -> %08x, faults %08x at %08x%08x by %08x %08x, route %08x", i, smr, s2,
        Rd(c->Smmu, 0x48), Rd(c->Smmu, 0x44), Rd(c->Smmu, 0x40), Rd(c->Smmu, 0x50), Rd(c->Smmu, 0x54),
        Rd(c->Route, 4 * 21));
    if (!smr)
        return;
    cb = ((2u << ((id1 >> 28) & 7)) + (s2 & 0xFF)) * ((id1 >> 31) ? 0x10000 : 0x1000);
    p = Map(0x15000000ull + cb);
    if (p) {
        Log(c, "smmu context %u: control %08x faults %08x at %08x%08x by %08x", s2 & 0xFF, Rd(p, 0), Rd(p, 0x58),
            Rd(p, 0x64), Rd(p, 0x60), Rd(p, 0x68));
        MmUnmapIoSpace((PVOID)p, PAGE_SIZE);
    }
}

static void AerLog(CTX *c, const char *who, volatile UCHAR *b)
{
    ULONG o = 0x100, i, h;
    Log(c, "%s: command/status %08x, link %08x", who, Rd(b, 4), b == c->Rc ? Rd(b, 0x80) : 0);
    for (i = 0; i < 32 && o >= 0x100; i++) {
        h = Rd(b, o);
        if (h == 0xFFFFFFFF || !h)
            break;
        if ((h & 0xFFFF) == 1)
            Log(c, "%s: errors %08x mask %08x corrected %08x header %08x %08x %08x %08x", who, Rd(b, o + 4),
                Rd(b, o + 8), Rd(b, o + 16), Rd(b, o + 28), Rd(b, o + 32), Rd(b, o + 36), Rd(b, o + 40));
        o = h >> 20 & 0xFFC;
    }
}

/* Once, right after the modem reports a fatal error; the link still runs for about 2.6 s. */
static void Autopsy(CTX *c)
{
    SmmuLog(c);
    AerLog(c, "phone port", c->Rc);
    /* Nothing is read from the modem itself: after its crash such a read can freeze the phone for good. */
}

static void Watcher(void *arg)
{
    CTX *c = arg;
    PORT a, b = {0};
    LARGE_INTEGER to;
    ULONG n = 0, lines = 0;
    BOOLEAN ok, done = FALSE;
    to.QuadPart = -100 * 10000LL;
    do {
        ok = PortRead(c, &a);
        if ((a.Link & 0x3F) == 0x12)
            a.Link = (a.Link & ~0x3Fu) | 0x11; /* L0s is as good as L0 */
        {
            PORT x = a, y = b;
            x.Pins &= ~0x11u;
            y.Pins &= ~0x11u;
            if ((RtlCompareMemory(&x, &y, sizeof x) != sizeof x && lines++ < 300) || (TRACE && n % 100 == 0))
                PortLog(c, n % 100 ? "change" : "state", &a, ok);
        }
        if (TRACE && n % 100 == 0 && n < 1000)
            SmmuLog(c);
        if (!done && (a.Pins & 0x10000) && a.Link) {
            done = TRUE;
            Autopsy(c);
        }
        b = a;
        n++;
    } while (KeWaitForSingleObject(&c->EvWatchStop, Executive, KernelMode, FALSE, &to) == STATUS_TIMEOUT);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---- lower side ---- */
static NTSTATUS LowIoctl(CTX *c, ULONG code, void *in, ULONG len)
{
    WDF_MEMORY_DESCRIPTOR m;
    WDF_REQUEST_SEND_OPTIONS o;
    WDF_REQUEST_SEND_OPTIONS_INIT(&o, 0);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&o, WDF_REL_TIMEOUT_IN_SEC(5));
    if (in)
        WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&m, in, len);
    return WdfIoTargetSendIoctlSynchronously(c->Low, NULL, code, in ? &m : NULL, NULL, &o, NULL);
}

static NTSTATUS LowWrite(CTX *c, void *buf, ULONG len)
{
    WDF_MEMORY_DESCRIPTOR m;
    WDF_REQUEST_SEND_OPTIONS o;
    WDF_REQUEST_SEND_OPTIONS_INIT(&o, 0);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&o, WDF_REL_TIMEOUT_IN_SEC(5));
    PORT p;
    if (c->Quiet)
        return STATUS_DEVICE_POWERED_OFF;
    BOOLEAN ok = PortRead(c, &p);
    if (!ok) {
        if (c->Refused++ < 20)
            PortLog(c, "not sent", &p, ok);
        return STATUS_DEVICE_NOT_READY;
    }
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&m, buf, len);
    return WdfIoTargetSendWriteSynchronously(c->Low, NULL, &m, NULL, &o, NULL);
}

/* One router packet; the payload is padded to 4 bytes as the protocol asks. */
static NTSTATUS RouterSend(CTX *c, ULONG type, ULONG srcPort, ULONG dstNode, ULONG dstPort, const void *p, ULONG len)
{
    ULONG tot = sizeof(HDR1) + ((len + 3) & ~3u);
    HDR1 *h;
    NTSTATUS s;
    if (len > PIPE_MAX || tot > PIPE_MAX)
        return STATUS_INVALID_BUFFER_SIZE;
    h = ExAllocatePool2(POOL_FLAG_NON_PAGED, tot, TAG);
    if (!h)
        return STATUS_INSUFFICIENT_RESOURCES;
    h->Ver = 1;
    h->Type = type;
    h->SrcNode = NODE_LOCAL;
    h->SrcPort = srcPort;
    h->Confirm = 0;
    h->Size = len;
    h->DstNode = dstNode;
    h->DstPort = dstPort;
    RtlCopyMemory(h + 1, p, len);
    s = LowWrite(c, h, tot);
    if (!NT_SUCCESS(s))
        Log(c, "send type %u to %u:%x failed %08x", type, dstNode, dstPort, s);
    ExFreePoolWithTag(h, TAG);
    return s;
}

static void SendCtrl(CTX *c, ULONG cmd, ULONG node, ULONG a, ULONG b)
{
    CTRL m = {cmd, a, b, 0, 0};
    RouterSend(c, cmd, PORT_CTRL, node, PORT_CTRL, &m, sizeof m);
}

/* ---- upper side (Lock held) ---- */
static void PushQmux(CTX *c, UCHAR svc, UCHAR cid, const void *sdu, ULONG n)
{
    PKT *p;
    ULONG tot = 6 + n;
    if (tot > PIPE_MAX) {
        Log(c, "drop: message of %u bytes", n);
        return;
    }
    if (c->RxCount >= 256) { /* nobody reads: drop the oldest */
        PKT *o = CONTAINING_RECORD(RemoveHeadList(&c->Rx), PKT, Link);
        ExFreePoolWithTag(o, TAG);
        c->RxCount--;
    }
    p = ExAllocatePool2(POOL_FLAG_NON_PAGED, FIELD_OFFSET(PKT, Buf) + tot, TAG);
    if (!p)
        return;
    p->Len = tot;
    p->Buf[0] = 1;
    p->Buf[1] = (UCHAR)(tot - 1);
    p->Buf[2] = (UCHAR)((tot - 1) >> 8);
    p->Buf[3] = 0x80;
    p->Buf[4] = svc;
    p->Buf[5] = cid;
    RtlCopyMemory(p->Buf + 6, sdu, n);
    if (!svc) { /* qcqmux.sys notes a request only after its write returned */
        InsertTailList(&c->Ctl, &p->Link);
        KeSetEvent(&c->EvCtl, IO_NO_INCREMENT, FALSE);
        return;
    }
    InsertTailList(&c->Rx, &p->Link);
    c->RxCount++;
    if (c->TopSet)
        KeSetEvent(c->Top.Data, IO_NO_INCREMENT, FALSE);
}

static void DropRx(CTX *c)
{
    while (!IsListEmpty(&c->Rx))
        ExFreePoolWithTag(CONTAINING_RECORD(RemoveHeadList(&c->Rx), PKT, Link), TAG);
    while (!IsListEmpty(&c->Ctl))
        ExFreePoolWithTag(CONTAINING_RECORD(RemoveHeadList(&c->Ctl), PKT, Link), TAG);
    c->RxCount = 0;
}

static void TellTop(CTX *c)
{
    if (c->TopSet && c->Ready && !c->TopUp) {
        c->TopUp = TRUE;
        Log(c, "upper driver: connected");
        KeSetEvent(c->Top.Up, IO_NO_INCREMENT, FALSE);
    }
}

static SRV *FindSrv(CTX *c, ULONG svc)
{
    for (ULONG i = 0; i < c->SrvCount; i++)
        if (c->Srv[i].Svc == svc)
            return &c->Srv[i];
    return NULL;
}

static void FreeCli(CTX *c, ULONG i, BOOLEAN tell)
{
    if (!c->Cli[i].Used)
        return;
    if (tell)
        SendCtrl(c, R_DEL_CLIENT, c->Cli[i].Node, NODE_LOCAL, PORT_BASE + i);
    c->Cli[i].Used = FALSE;
}

/* ---- QMI control service ---- */
static void CtlReply(CTX *c, UCHAR txn, USHORT msg, USHORT err, const void *tlv, ULONG n)
{
    static const ULONG room = 1200;
    UCHAR *b;
    if (n > room - 13 || !(b = ExAllocatePool2(POOL_FLAG_NON_PAGED, room, TAG)))
        return;
    b[0] = 1;
    b[1] = txn;
    *(USHORT UNALIGNED *)(b + 2) = msg;
    *(USHORT UNALIGNED *)(b + 4) = (USHORT)(7 + n);
    b[6] = 2;
    b[7] = 4;
    b[8] = 0;
    b[9] = err ? 1 : 0;
    b[10] = 0;
    *(USHORT UNALIGNED *)(b + 11) = err;
    if (n)
        RtlCopyMemory(b + 13, tlv, n);
    PushQmux(c, 0, 0, b, 13 + n);
    ExFreePoolWithTag(b, TAG);
}

static const UCHAR *Tlv(const UCHAR *p, ULONG n, UCHAR id, ULONG *len)
{
    while (n >= 3) {
        ULONG l = p[1] | p[2] << 8;
        if (l > n - 3)
            break;
        if (p[0] == id) {
            *len = l;
            return p + 3;
        }
        p += 3 + l;
        n -= 3 + l;
    }
    return NULL;
}

static void Control(CTX *c, const UCHAR *s, ULONG n)
{
    ULONG l = 0, i;
    UCHAR txn;
    USHORT msg;
    const UCHAR *t;
    UCHAR r[8];
    if (n < 6 || s[0] != 0)
        return;
    txn = s[1];
    msg = (USHORT)(s[2] | s[3] << 8);
    t = Tlv(s + 6, min(n - 6, (ULONG)(s[4] | s[5] << 8)), 1, &l);
    Log(c, "control request %02x svc %d", msg, t && l ? t[0] : -1);
    switch (msg) {
    case 0x20: /* instance id */
        if (!t || l < 1)
            goto bad;
        r[0] = 1;
        r[1] = 2;
        r[2] = 0;
        r[3] = t[0];
        r[4] = 0;
        CtlReply(c, txn, msg, 0, r, 5);
        break;
    case 0x21: { /* service list: id, major, minor */
        UCHAR *b = ExAllocatePool2(POOL_FLAG_NON_PAGED, 1100, TAG);
        ULONG k = 0;
        UCHAR seen[32] = {0};
        if (!b)
            return;
        b[4] = 0;
        b[5] = 1;
        b[6] = 0;
        b[7] = 5;
        b[8] = 0;
        k = 1; /* control service 1.5 */
        for (i = 0; i < c->SrvCount && k < 200; i++) {
            ULONG v = c->Srv[i].Svc;
            UCHAR *e = b + 4 + k * 5;
            if (!v || v > 255 || seen[v >> 3] & 1 << (v & 7))
                continue;
            seen[v >> 3] |= (UCHAR)(1 << (v & 7));
            e[0] = (UCHAR)v;
            e[1] = (UCHAR)c->Srv[i].Inst;
            e[2] = 0;
            e[3] = e[4] = 0;
            k++;
        }
        b[0] = 1;
        b[1] = (UCHAR)(1 + k * 5);
        b[2] = (UCHAR)((1 + k * 5) >> 8);
        b[3] = (UCHAR)k;
        CtlReply(c, txn, msg, 0, b, 4 + k * 5);
        ExFreePoolWithTag(b, TAG);
        break;
    }
    case 0x22: { /* new client */
        SRV *v;
        UCHAR cid = 0;
        ULONG slot = MAX_CLI;
        if (!t || l < 1)
            goto bad;
        v = FindSrv(c, t[0]);
        if (!v) {
            Log(c, "service %u is not offered by the modem", t[0]);
            CtlReply(c, txn, msg, 31, NULL, 0);
            break;
        }
        for (i = 0; i < MAX_CLI; i++)
            if (!c->Cli[i].Used) {
                slot = i;
                break;
            }
        for (ULONG q = 1; q < 255 && !cid; q++) {
            for (i = 0; i < MAX_CLI; i++)
                if (c->Cli[i].Used && c->Cli[i].Svc == t[0] && c->Cli[i].Cid == q)
                    break;
            if (i == MAX_CLI)
                cid = (UCHAR)q;
        }
        if (slot == MAX_CLI || !cid) {
            CtlReply(c, txn, msg, 5, NULL, 0);
            break;
        }
        c->Cli[slot].Svc = t[0];
        c->Cli[slot].Cid = cid;
        c->Cli[slot].Node = v->Node;
        c->Cli[slot].Port = v->Port;
        c->Cli[slot].Used = TRUE;
        r[0] = 1;
        r[1] = 2;
        r[2] = 0;
        r[3] = t[0];
        r[4] = cid;
        CtlReply(c, txn, msg, 0, r, 5);
        break;
    }
    case 0x23: /* release client */
        if (!t || l < 2)
            goto bad;
        for (i = 0; i < MAX_CLI; i++)
            if (c->Cli[i].Used && c->Cli[i].Svc == t[0] && c->Cli[i].Cid == t[1])
                FreeCli(c, i, TRUE);
        r[0] = 1;
        r[1] = 2;
        r[2] = 0;
        r[3] = t[0];
        r[4] = t[1];
        CtlReply(c, txn, msg, 0, r, 5);
        break;
    case 0x26: { /* data format: accept what is asked */
        ULONG m = n - 6;
        CtlReply(c, txn, msg, 0, s + 6, min(m, 200u));
        break;
    }
    case 0x27: /* sync: forget all clients */
        for (i = 0; i < MAX_CLI; i++)
            FreeCli(c, i, TRUE);
        CtlReply(c, txn, msg, 0, NULL, 0);
        break;
    default: CtlReply(c, txn, msg, 94, NULL, 0); break;
    }
    return;
bad:
    CtlReply(c, txn, msg, 1, NULL, 0);
}

#include "qctftp.inc"

/* ---- packets from the modem (Lock held) ---- */
static WDFDEVICE IpcDev;
static WDFQUEUE IpcRxQ, IpcEvtQ; /* waiting requests of \\.\IPC */

/* Answer the requests of this port that can be answered now. The lock is held. */
static void IpcKick(USR *u)
{
    WDFREQUEST r;
    if (!u->Ipc)
        return;
    while (!IsListEmpty(&u->Rx) && NT_SUCCESS(WdfIoQueueRetrieveRequestByFileObject(IpcRxQ, u->File, &r)))
        WdfRequestCompleteWithInformation(r, STATUS_SUCCESS, CONTAINING_RECORD(u->Rx.Flink, PKT, Link)->Len);
    while (!IsListEmpty(&u->Evt) && NT_SUCCESS(WdfIoQueueRetrieveRequestByFileObject(IpcEvtQ, u->File, &r))) {
        PKT *k = CONTAINING_RECORD(u->Evt.Flink, PKT, Link);
        WDF_REQUEST_PARAMETERS q;
        NTSTATUS s = STATUS_SUCCESS;
        void *b;
        WDF_REQUEST_PARAMETERS_INIT(&q);
        WdfRequestGetParameters(r, &q);
        if (q.Parameters.DeviceIoControl.IoControlCode == IOCTL_IPC_EVENT) {
            s = WdfRequestRetrieveOutputBuffer(r, sizeof(IPC_EVT), &b, NULL);
            if (NT_SUCCESS(s)) {
                RtlCopyMemory(b, k->Buf, sizeof(IPC_EVT));
                RemoveEntryList(&k->Link);
                u->EvtCount--;
                ExFreePoolWithTag(k, TAG);
            }
        }
        WdfRequestCompleteWithInformation(r, s, NT_SUCCESS(s) ? sizeof(IPC_EVT) : 0);
    }
}

static void IpcTell(CTX *c, ULONG type, const SRV *v)
{
    for (ULONG i = 0; i < MAX_USR; i++) {
        USR *u = &c->Usr[i];
        IPC_EVT e = {type, *v};
        PKT *k;
        if (!u->Used || !u->Ipc || u->EvtCount >= 256)
            continue;
        k = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(PKT) + sizeof e, TAG);
        if (!k)
            continue;
        k->Len = sizeof e;
        RtlCopyMemory(k->Buf, &e, sizeof e);
        InsertTailList(&u->Evt, &k->Link);
        u->EvtCount++;
        IpcKick(u);
    }
}

static void IpcLog(CTX *c, const USR *u, char dir, ULONG node, ULONG port, const UCHAR *p, ULONG n)
{
    ULONG svc = 0, err = 0;
    if (!IPC_LOG || !u->Ipc || n < 7)
        return;
    for (ULONG i = 0; i < c->SrvCount; i++)
        if (c->Srv[i].Node == node && c->Srv[i].Port == port)
            svc = c->Srv[i].Svc;
    if (p[0] == 2)
        for (ULONG k = 7; k + 7 <= n; k += 3 + (p[k + 1] | p[k + 2] << 8))
            if (p[k] == 2) {
                err = p[k + 5] | p[k + 6] << 8;
                break;
            }
    Log(c, "ipc %x %c svc %u flags %u msg %04x len %u err %u", u->Local, dir, svc, p[0], p[3] | p[4] << 8, n, err);
}

/* wmril.dll handles two subscriptions only if the second one is GSM alone; it stops at start when both have every radio,
 * as this modem reports. Its port therefore sees the capabilities (DMS 0x20) of the first subscription. The modem's
 * settings and the other users of the service are not touched. Shortens the message in place, returns the new size. */
static ULONG OneSim(UCHAR *p, ULONG n)
{
    ULONG o = 7;
    if (n < 7 || p[0] != 2 || p[3] != 0x20 || p[4])
        return n;
    for (ULONG k = 7; k < n;) {
        ULONG l, t, w;
        UCHAR *v = p + k + 3, *d = p + o + 3;
        if (n - k < 3 || (l = p[k + 1] | p[k + 2] << 8) > n - k - 3)
            return n;
        t = p[k];
        w = l;
        k += 3 + l;
        if (t == 0x13 && l >= 12 && v[0] == 2 && v[1] && v[3] == 2) { /* max, sets {active, count, masks} */
            RtlMoveMemory(d + 4, v + 4, 8);
            d[0] = d[1] = d[2] = d[3] = 1;
            w = 12;
        } else if (t == 0x1A && l >= 13 && v[0] == 2 && v[2] && v[3] == 2) { /* max, active, sets {count, masks}, set */
            RtlMoveMemory(d + 4, v + 4, 8);
            d[0] = d[1] = d[2] = d[3] = 1;
            d[12] = 0;
            w = 13;
        } else if ((t == 0x14 && l == 2) || ((t == 0x18 || t == 0x1D) && l == 1)) { /* numbers of subscriptions */
            RtlFillMemory(d, l, 1);
        } else if ((t == 0x15 || t == 0x16 || t == 0x17 || t == 0x19 || t == 0x1C || t == 0x1E) && l >= 3 && l & 1 &&
                   v[0] == 2) { /* list with one entry for each */
            w = 1 + (l - 1) / 2;
            RtlMoveMemory(d + 1, v + 1, w - 1);
            d[0] = 1;
        } else
            RtlMoveMemory(d, v, l);
        p[o] = (UCHAR)t;
        p[o + 1] = (UCHAR)w;
        p[o + 2] = (UCHAR)(w >> 8);
        o += 3 + w;
    }
    p[5] = (UCHAR)(o - 7);
    p[6] = (UCHAR)((o - 7) >> 8);
    return o;
}

/* The same for the SIM card service: with one subscription wmril.dll also wants a card status (0x2F, 0x32) of one slot, or
 * it reports no slot at all. The status lists the second slot of the phone even when it is empty; only the first is left. */
static ULONG OneCard(UCHAR *p, ULONG n)
{
    ULONG l, e, i;
    UCHAR *v;
    if (n < 7 || !((p[0] == 2 && p[3] == 0x2F) || (p[0] == 4 && p[3] == 0x32)) || p[4])
        return n;
    for (ULONG k = 7; n - k >= 3; k += 3 + l) {
        v = p + k + 3;
        if ((l = p[k + 1] | p[k + 2] << 8) > n - k - 3)
            return n;
        if (p[k] != 0x10) {
            if (k + 3 + l >= n)
                return n;
            continue;
        }
        /* four indexes {application, slot}, number of slots, slots {state, PIN 3, error, number of applications,
         * applications {type, state, personalization 4, length of the name, name, PINs 7}} */
        if (l < 15 || v[8] < 2)
            return n;
        for (e = 15, i = 0; i < v[14]; i++) {
            if (e + 7 > l || e + 14 + v[e + 6] > l)
                return n;
            e += 14 + v[e + 6];
        }
        for (i = 0; i < 8; i += 2)
            if (v[i + 1])
                v[i] = v[i + 1] = 0xFF;
        v[8] = 1;
        RtlMoveMemory(v + e, v + l, n - k - 3 - l);
        p[k + 1] = (UCHAR)e;
        p[k + 2] = (UCHAR)(e >> 8);
        n -= l - e;
        p[5] = (UCHAR)(n - 7);
        p[6] = (UCHAR)((n - 7) >> 8);
        return n;
    }
    return n;
}

/* ---- sound DSP ---- */
/* One router packet for the DSP or the modem; the sender's address stays. Lock held. */
static void DspFwd(CTX *c, BOOLEAN toDsp, ULONG type, ULONG node, ULONG port, ULONG confirm, ULONG dstNode,
                   ULONG dstPort, const void *p, ULONG len)
{
    ULONG tot = sizeof(HDR1) + ((len + 3) & ~3u);
    HDR1 *h;
    if ((toDsp && !c->DspUp) || (!toDsp && !c->PipeUp) || len > PIPE_MAX || tot > PIPE_MAX)
        return;
    h = ExAllocatePool2(POOL_FLAG_NON_PAGED, tot, TAG);
    if (!h)
        return;
    h->Ver = 1;
    h->Type = type;
    h->SrcNode = node;
    h->SrcPort = port;
    h->Confirm = confirm;
    h->Size = len;
    h->DstNode = dstNode;
    h->DstPort = dstPort;
    RtlCopyMemory(h + 1, p, len);
    if (type == R_DATA && (toDsp ? c->ToDsp++ : c->ToModem++) < 40)
        Log(c, "%s: %u:%x -> %u:%x, %u bytes", toDsp ? "to DSP" : "from DSP", node, port, dstNode, dstPort, len);
#if DSP_TRACE /* voice commands between the two chips */
    if (type == R_DATA && (toDsp ? c->ToDsp : c->ToModem) < 200 && (dstPort == 9 || port == 9 || dstPort == 0xC || port == 0xC))
        for (ULONG o = 0; o < len && o < 96; o += 24) {
            char x[24 * 3 + 1];
            ULONG k;
            for (k = 0; k < 24 && o + k < len; k++)
                RtlStringCbPrintfA(x + 3 * k, 4, "%02x ", ((const UCHAR *)p)[o + k]);
            Log(c, "    %02x: %s", o, x);
        }
#endif
    if (type != R_DATA && type != R_NEW_SERVER)
        Log(c, "%s: control %u from %u:%x", toDsp ? "to DSP" : "from DSP", type, node, port);
    if (toDsp) {
        DSP_MSG m = {tot, h};
        ExNotifyCallback(c->DspCb, (PVOID)DSP_TO, &m); /* it only copies */
    } else {
        NTSTATUS s = LowWrite(c, h, tot);
        if (!NT_SUCCESS(s))
            Log(c, "DSP message to modem failed %08x", s);
    }
    ExFreePoolWithTag(h, TAG);
}

/* A control message for the other side. The modem's two processors take it only with their own address. */
static void DspCtrl(CTX *c, BOOLEAN toDsp, ULONG type, ULONG node, ULONG port, const void *p, ULONG len)
{
    if (toDsp) {
        DspFwd(c, TRUE, type, node, port, 0, NODE_DSP, PORT_CTRL, p, len);
        return;
    }
    DspFwd(c, FALSE, type, node, port, 0, 2, PORT_CTRL, p, len);
    DspFwd(c, FALSE, type, node, port, 0, 3, PORT_CTRL, p, len);
}

/* The modem registers at the DSP's voice command service once, soon after its own start. The sound driver is not there
   yet at that time, so the registration is given to the DSP before the modem's first command. */
static void DspRegister(CTX *c, ULONG node, ULONG port, ULONG dstPort, const UCHAR *p, ULONG n)
{
    ULONG i;
    USHORT m[10];
    for (i = 0; i < c->DspCount && (c->Dsp[i].Svc != SVC_VOICE_CMD || c->Dsp[i].Port != dstPort); i++)
        ;
    if (i == c->DspCount || n < sizeof m || (c->VoiceNode == node && c->VoicePort == port))
        return;
    c->VoiceNode = node;
    c->VoicePort = port;
    if (*(const ULONG UNALIGNED *)(p + 16) == CMD_REGISTER)
        return;
    RtlCopyMemory(m, p, sizeof m); /* sender and receiver stay */
    m[0] = 0x0251;                 /* command, header of 20 bytes, no data */
    m[1] = sizeof m;
    m[6] = m[7] = 0;
    m[8] = (USHORT)CMD_REGISTER;
    m[9] = (USHORT)(CMD_REGISTER >> 16);
    Log(c, "modem %u:%x registered for voice commands", node, port);
    DspFwd(c, TRUE, R_DATA, node, port, 0, NODE_DSP, dstPort, m, sizeof m);
}

/* Announces one service to the other side, or takes it back. */
static void DspService(CTX *c, BOOLEAN toDsp, ULONG type, const SRV *v)
{
    CTRL m = {type, v->Svc, v->Inst, v->Node, v->Port};
    DspCtrl(c, toDsp, type, v->Node, PORT_CTRL, &m, sizeof m);
}

static void DspCall(CTX *c, BOOLEAN on)
{
    if (c->Call == on)
        return;
    c->Call = on;
    Log(c, "call sound %s", on ? "on" : "off");
    if (c->DspCb)
        ExNotifyCallback(c->DspCb, (PVOID)DSP_CALL, (PVOID)(ULONG_PTR)on);
}

/* Voice service, "all call status" indication: does a call need sound? Not while it only rings, waits or has ended. */
static void DspVoice(CTX *c, const UCHAR *p, ULONG n)
{
    ULONG o, l, k;
    BOOLEAN on = FALSE;
    if (n < 7 || p[0] != 4 || p[3] != 0x2E || p[4])
        return;
    for (o = 7; o + 3 <= n; o += 3 + l) {
        l = p[o + 1] | p[o + 2] << 8;
        if (l > n - o - 3)
            return;
        if (p[o] != 1 || !l)
            continue;
        for (k = 0; k < p[o + 3] && 1 + 7 * (k + 1) <= l; k++) {
            UCHAR st = p[o + 4 + 7 * k + 1];
            if (st == 1 || (st >= 3 && st <= 6) || st == 8) /* 10 = being set up: also before it rings */
                on = TRUE;
        }
        DspCall(c, on);
        return;
    }
}

static void FromDsp(CTX *c, const UCHAR *p, ULONG n)
{
    ULONG type, node, port, confirm, size, dnode, dport, off, i;
    if (n >= sizeof(HDR1) && *(ULONG UNALIGNED *)p == 1) {
        HDR1 h;
        RtlCopyMemory(&h, p, sizeof h);
        type = h.Type;
        node = h.SrcNode;
        port = h.SrcPort;
        confirm = h.Confirm;
        size = h.Size;
        dnode = h.DstNode;
        dport = h.DstPort;
        off = sizeof h;
    } else if (n >= sizeof(HDR2) && p[0] == 3) {
        HDR2 h;
        RtlCopyMemory(&h, p, sizeof h);
        type = h.Type;
        node = h.SrcNode;
        port = h.SrcPort == 0xFFFE ? PORT_CTRL : h.SrcPort;
        confirm = h.Flags & 1;
        size = h.Size;
        dnode = h.DstNode == 0xFFFF ? NODE_ANY : h.DstNode;
        dport = h.DstPort == 0xFFFE ? PORT_CTRL : h.DstPort;
        off = sizeof h + h.OptLen * 4;
    } else
        return;
    if (off > n || size > n - off)
        return;
    p += off;
    if (type == R_DATA || type == R_RESUME_TX) {
        if (dnode != NODE_LOCAL && dnode != NODE_ANY)
            DspFwd(c, FALSE, type, node, port, confirm, dnode, dport, p, size);
        return;
    }
    if (type == R_HELLO) {
        Log(c, "DSP router says hello, node %u", node);
        for (i = 0; i < c->SrvCount; i++)
            DspService(c, TRUE, R_NEW_SERVER, &c->Srv[i]);
        return;
    }
    if (size >= sizeof(CTRL) && (type == R_NEW_SERVER || type == R_DEL_SERVER)) {
        CTRL m;
        SRV v;
        RtlCopyMemory(&m, p, sizeof m);
        v.Svc = m.A;
        v.Inst = m.B;
        v.Node = m.C;
        v.Port = m.D;
        for (i = 0; i < c->DspCount; i++)
            if (c->Dsp[i].Node == v.Node && c->Dsp[i].Port == v.Port)
                break;
        if (type == R_NEW_SERVER && i == c->DspCount && i < MAX_DSP) {
            c->Dsp[c->DspCount++] = v;
            Log(c, "DSP service %u instance %x at %u:%x", v.Svc, v.Inst, v.Node, v.Port);
        } else if (type == R_DEL_SERVER && i < c->DspCount)
            c->Dsp[i] = c->Dsp[--c->DspCount];
        if (c->Hello)
            DspService(c, FALSE, type, &v);
        return;
    }
    if (type == R_BYE || type == R_DEL_CLIENT)
        DspCtrl(c, FALSE, type, node, port, p, size);
}

/* Passive level, no lock held, except for messages that this driver sent itself (ignored here). */
static void DspEvent(PVOID ctx, PVOID what, PVOID arg)
{
    CTX *c = ctx;
    ULONG i;
    switch ((ULONG_PTR)what) {
    case DSP_WHO:
        ExNotifyCallback(c->DspCb, (PVOID)DSP_HOST_UP, NULL);
        break;
    case DSP_UP: {
        HDR1 h = {1, R_HELLO, NODE_LOCAL, PORT_CTRL, 0, sizeof(CTRL), NODE_DSP, PORT_CTRL};
        CTRL m = {R_HELLO, 0, 0, 0, 0};
        UCHAR b[sizeof h + sizeof m];
        DSP_MSG d = {sizeof b, b};
        RtlCopyMemory(b, &h, sizeof h);
        RtlCopyMemory(b + sizeof h, &m, sizeof m);
        WdfWaitLockAcquire(c->Lock, NULL);
        Log(c, "sound DSP connected");
        c->DspUp = TRUE;
        c->DspCount = 0;
        c->VoiceNode = c->VoicePort = 0;
        ExNotifyCallback(c->DspCb, (PVOID)DSP_TO, &d);
        for (i = 0; i < c->SrvCount; i++)
            DspService(c, TRUE, R_NEW_SERVER, &c->Srv[i]);
        WdfWaitLockRelease(c->Lock);
        break;
    }
    case DSP_FROM:
        WdfWaitLockAcquire(c->Lock, NULL);
        FromDsp(c, ((DSP_MSG *)arg)->Data, ((DSP_MSG *)arg)->Len);
        WdfWaitLockRelease(c->Lock);
        break;
    }
}

static void DspStart(CTX *c)
{
    UNICODE_STRING nm = RTL_CONSTANT_STRING(L"\\Callback\\UmiIpcRouter");
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &nm, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
    if (c->DspCb || !NT_SUCCESS(ExCreateCallback(&c->DspCb, &oa, TRUE, TRUE)))
        return;
    c->DspReg = ExRegisterCallback(c->DspCb, DspEvent, c);
    ExNotifyCallback(c->DspCb, (PVOID)DSP_HOST_UP, NULL);
}

static void DspStop(CTX *c)
{
    if (!c->DspCb)
        return;
    if (c->DspReg)
        ExUnregisterCallback(c->DspReg); /* waits for a running DspEvent */
    WdfWaitLockAcquire(c->Lock, NULL);
    ExNotifyCallback(c->DspCb, (PVOID)DSP_CALL, NULL);
    ObDereferenceObject(c->DspCb);
    c->DspReg = c->DspCb = NULL;
    c->DspUp = FALSE;
    WdfWaitLockRelease(c->Lock);
}

static void FromModem(CTX *c, UCHAR *p, ULONG n)
{
    ULONG dnode;
    ULONG type, node, port, confirm, size, dport, off, i;
    if (n >= sizeof(HDR1) && *(ULONG *)p == 1) {
        HDR1 *h = (HDR1 *)p;
        type = h->Type;
        node = h->SrcNode;
        port = h->SrcPort;
        confirm = h->Confirm;
        size = h->Size;
        dport = h->DstPort;
        dnode = h->DstNode;
        off = sizeof *h;
    } else if (n >= sizeof(HDR2) && p[0] == 3) {
        HDR2 *h = (HDR2 *)p;
        type = h->Type;
        node = h->SrcNode;
        port = h->SrcPort;
        confirm = h->Flags & 1;
        size = h->Size;
        dport = h->DstPort;
        dnode = h->DstNode;
        off = sizeof *h + h->OptLen * 4;
        if (port == 0xFFFE)
            port = PORT_CTRL;
        if (dport == 0xFFFE)
            dport = PORT_CTRL;
    } else {
        Log(c, "unknown packet, %u bytes, first word %08x", n, n >= 4 ? *(ULONG *)p : 0);
        return;
    }
    if (off > n || size > n - off) {
        Log(c, "bad size %u in packet of %u", size, n);
        return;
    }
    p += off;
    if (dnode == NODE_DSP && (type == R_DATA || type == R_RESUME_TX)) {
        if (type == R_DATA)
            DspRegister(c, node, port, dport, p, size);
        DspFwd(c, TRUE, type, node, port, confirm, dnode, dport, p, size);
        return;
    }
    if (type == R_DATA) {
        i = dport - PORT_BASE;
        if (size > 7 && p[0] == 4 && p[3] == 0x2E) {
            SRV *v = FindSrv(c, 9);
            if (v && v->Node == node && v->Port == port)
                DspVoice(c, p, size);
        }
        if (dport == PORT_FS)
            FsRequest(c, node, port, p, size);
        else if (dport - 0x6000 < 0x1000)
            FsPacket(c, dport, p, size);
        if (dport == PORT_ALIVE && size >= 7 && p[3] == 0x2D && !p[4] &&
            ++c->Answers) /* operating mode: 0 online, 1 low power, 5 waiting for the host after its start */
            for (ULONG k = 7; k + 4 <= size; k += 3 + (p[k + 1] | p[k + 2] << 8))
                if (p[k] == 1) {
                    if (c->Mode != p[k + 3])
                        Log(c, "modem operating mode %u", p[k + 3]);
                    c->Mode = p[k + 3];
                }
        for (ULONG q = 0; q < MAX_USR && dport - PORT_USER < 0x1000 && size; q++) {
            USR *u = &c->Usr[q];
            ULONG h = u->Raw ? 8 : 0;
            PKT *k;
            if (!u->Bound || u->Local != dport)
                continue;
            k = u->Count < 256 ? ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(PKT) + h + size, TAG) : NULL;
            if (k) {
                k->Len = h + size;
                if (h) {
                    ((ULONG UNALIGNED *)k->Buf)[0] = node;
                    ((ULONG UNALIGNED *)k->Buf)[1] = port;
                }
                RtlCopyMemory(k->Buf + h, p, size);
                for (ULONG j = 0; u->Ipc && j < c->SrvCount; j++)
                    if (c->Srv[j].Node == node && c->Srv[j].Port == port) {
                        if (c->Srv[j].Svc == 2)
                            k->Len = h + OneSim(k->Buf + h, size);
                        else if (c->Srv[j].Svc == 11)
                            k->Len = h + OneCard(k->Buf + h, size);
                        break;
                    }
                InsertTailList(&u->Rx, &k->Link);
                u->Count++;
                if (u->Event)
                    KeSetEvent(u->Event, IO_NO_INCREMENT, FALSE);
                IpcLog(c, u, '<', node, port, p, size);
                IpcKick(u);
            }
            break;
        }
        if (i < MAX_CLI && c->Cli[i].Used) {
            if (TRACE && size >= 7)
                Log(c, "from modem: svc %u cid %u flags %u msg %04x len %u", c->Cli[i].Svc, c->Cli[i].Cid, p[0],
                    p[3] | p[4] << 8, size);
            if (c->Cli[i].Svc == 16)
                LogShort(c, "<", p, size);
            if (c->Cli[i].Svc == 16 && size >= 14 && p[0] == 2 && p[3] == 0x3A && !p[4] && p[7] == 2 && (p[10] | p[11]))
                c->LockFail++;
            PushQmux(c, c->Cli[i].Svc, c->Cli[i].Cid, p, size);
        }
        if (confirm) {
            CTRL m = {R_RESUME_TX, NODE_LOCAL, dport, 0, 0};
            RouterSend(c, R_RESUME_TX, dport, node, port, &m, sizeof m);
        }
        return;
    }
    if (type == R_HELLO) {
        Log(c, "modem router says hello, node %u", node);
        if (!c->Hello) {
            c->Hello = TRUE;
            c->LastSrv = NowMs();
            SendCtrl(c, R_HELLO, NODE_ANY, 0, 0);
        }
        for (i = 0; i < c->DspCount; i++)
            DspService(c, FALSE, R_NEW_SERVER, &c->Dsp[i]);
        if (!c->FsOffered)
            FsOffer(c);
        return;
    }
    if (type == R_BYE || type == R_DEL_CLIENT)
        DspCtrl(c, TRUE, type, node, port, p, size);
    if (size < 12)
        return;
    {
        CTRL m = {0};
        RtlCopyMemory(&m, p, min(size, sizeof m));
        if (type == R_NEW_SERVER && size >= sizeof m) {
            for (i = 0; i < c->SrvCount; i++)
                if (c->Srv[i].Node == m.C && c->Srv[i].Port == m.D)
                    return;
            Log(c, "service %u instance %x at %u:%x", m.A, m.B, m.C, m.D);
            if (c->SrvCount < MAX_SRV) {
                SRV v = {m.A, m.B, m.C, m.D};
                c->Srv[c->SrvCount++] = v;
                IpcTell(c, IPC_EVT_SERVER, &v);
                DspService(c, TRUE, R_NEW_SERVER, &v);
            }
            c->LastSrv = NowMs();
            if (!c->Hello) { /* after a restart the list comes without a hello */
                c->Hello = TRUE;
                for (i = 0; i < c->DspCount; i++)
                    DspService(c, FALSE, R_NEW_SERVER, &c->Dsp[i]);
            }
            if (!c->FsOffered)
                FsOffer(c);
            if (m.C != 2 && !c->FsMain) {
                c->FsMain = TRUE;
                FsOffer(c);
            } /* after a restart the list comes without a hello */
        } else if (type == R_DEL_SERVER && size >= sizeof m) {
            Log(c, "service %u at %u:%x is gone", m.A, m.C, m.D);
            for (i = 0; i < c->SrvCount; i++)
                if (c->Srv[i].Node == m.C && c->Srv[i].Port == m.D) {
                    IpcTell(c, IPC_EVT_SERVER_OUT, &c->Srv[i]);
                    DspService(c, TRUE, R_DEL_SERVER, &c->Srv[i]);
                    c->Srv[i] = c->Srv[--c->SrvCount];
                    break;
                }
            for (i = 0; i < MAX_CLI; i++)
                if (c->Cli[i].Used && c->Cli[i].Node == m.C && c->Cli[i].Port == m.D)
                    FreeCli(c, i, FALSE);
        }
    }
}

static void UsrDrop(USR *u)
{
    while (u->Used && !IsListEmpty(&u->Rx))
        ExFreePoolWithTag(CONTAINING_RECORD(RemoveHeadList(&u->Rx), PKT, Link), TAG);
    if (u->Event && u->Bound)
        KeSetEvent(u->Event, IO_NO_INCREMENT, FALSE); /* the owner sees at its next read that the service is gone */
    u->Count = 0;
    u->Bound = u->Raw = u->Ipc; /* a router port stays open; it hears that its services are gone */
    u->Offer = FALSE;
}

static void UsrFree(USR *u)
{
    UsrDrop(u);
    while (u->Used && u->Ipc && !IsListEmpty(&u->Evt))
        ExFreePoolWithTag(CONTAINING_RECORD(RemoveHeadList(&u->Evt), PKT, Link), TAG);
    u->EvtCount = 0;
    u->Bound = u->Raw = u->Ipc = FALSE;
    if (u->Event)
        ObDereferenceObject(u->Event);
    u->Event = NULL;
    u->Used = FALSE;
}

static void PipeReset(CTX *c)
{
    DspCall(c, FALSE);
    c->VoiceNode = c->VoicePort = 0;
    for (ULONG k = 0; k < c->SrvCount; k++) {
        IpcTell(c, IPC_EVT_SERVER_OUT, &c->Srv[k]);
        DspService(c, TRUE, R_DEL_SERVER, &c->Srv[k]);
    }
    for (ULONG k = 0; k < MAX_USR; k++)
        UsrDrop(&c->Usr[k]);
    FsReset(c);
    c->Hello = c->Ready = FALSE;
    c->SrvCount = 0;
    c->Mode = 0xFF;
    c->Online = 0;
    RtlZeroMemory(c->Cli, sizeof c->Cli);
    DropRx(c);
}

static void Worker(void *arg)
{
    CTX *c = arg;
    PIPE_EVENTS ev = {&c->EvData, &c->EvUp, &c->EvDown};
    NTSTATUS s;
    BOOLEAN reg = FALSE;
    void *w[5] = {&c->EvStop, &c->EvData, &c->EvUp, &c->EvDown, &c->EvCtl};
    KWAIT_BLOCK wb[5];
    UNICODE_STRING nm = RTL_CONSTANT_STRING(L"\\SystemRoot\\Temp\\qcipcmux.log");
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io;
    InitializeObjectAttributes(&oa, &nm, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateFile(&c->Log, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &io, NULL, FILE_ATTRIBUTE_NORMAL,
                                 FILE_SHARE_READ, FILE_OPEN_IF,
                                 FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE | FILE_WRITE_THROUGH, NULL, 0)))
        c->Log = NULL;
    Log(c, "---- start");
    for (;;) {
        LARGE_INTEGER to;
        to.QuadPart = (reg && c->Ready ? -KEEPALIVE_MS : -250) * 10000LL;
        if (!reg) {
            s = LowIoctl(c, IOCTL_PIPE_REGISTER, &ev, sizeof ev);
            if (NT_SUCCESS(s)) {
                reg = TRUE;
                Log(c, "pipe registered");
            }
        }
        s = KeWaitForMultipleObjects(5, w, WaitAny, Executive, KernelMode, FALSE,
                                     reg && (!c->PipeUp || (c->Ready && !KEEPALIVE)) ? NULL : &to, wb);
        if (s == STATUS_WAIT_0)
            break;
        if (s == STATUS_WAIT_0 + 4) {
            LARGE_INTEGER d;
            d.QuadPart = -20 * 10000LL;
            KeDelayExecutionThread(KernelMode, FALSE, &d);
            WdfWaitLockAcquire(c->Lock, NULL);
            while (!IsListEmpty(&c->Ctl)) {
                InsertTailList(&c->Rx, RemoveHeadList(&c->Ctl));
                c->RxCount++;
            }
            if (c->TopSet && c->RxCount)
                KeSetEvent(c->Top.Data, IO_NO_INCREMENT, FALSE);
            WdfWaitLockRelease(c->Lock);
        }
        WdfWaitLockAcquire(c->Lock, NULL);
        if (s == STATUS_WAIT_0 + 3) {
            Log(c, "pipe down");
            PipeReset(c);
            c->PipeUp = FALSE;
            if (c->TopSet && c->TopUp) {
                c->TopUp = FALSE;
                KeSetEvent(c->Top.Down, IO_NO_INCREMENT, FALSE);
            }
        } else if (s == STATUS_WAIT_0 + 2 && !c->PipeUp) {
            Log(c, "pipe up");
            PipeReset(c);
            c->PipeUp = TRUE;
            c->UpTime = NowMs();
            c->LastHello = 0;
        }
        WdfWaitLockRelease(c->Lock);
        /* every wake: take all waiting packets */
        while (reg) {
            WDF_MEMORY_DESCRIPTOR m;
            ULONG_PTR got = 0;
            WDF_REQUEST_SEND_OPTIONS o;
            WDF_REQUEST_SEND_OPTIONS_INIT(&o, 0);
            WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&o, WDF_REL_TIMEOUT_IN_SEC(5));
            WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&m, c->RxBuf, PIPE_MAX);
            s = WdfIoTargetSendReadSynchronously(c->Low, NULL, &m, NULL, &o, &got);
            if (!NT_SUCCESS(s) || !got)
                break;
            WdfWaitLockAcquire(c->Lock, NULL);
            FromModem(c, c->RxBuf, (ULONG)got);
            WdfWaitLockRelease(c->Lock);
            if (KeReadStateEvent(&c->EvStop))
                break;
        }
        WdfWaitLockAcquire(c->Lock, NULL);
        if (c->PipeUp && !c->Hello && NowMs() - c->LastHello > 2000 && NowMs() - c->UpTime < 60000) {
            c->LastHello = NowMs();
            Log(c, "hello to modem");
            SendCtrl(c, R_HELLO, NODE_ANY, 0, 0);
        }
        /* the list is complete when nothing new came for 1.5 s */
        if (c->PipeUp && c->Hello && !c->Ready && c->SrvCount && NowMs() - c->LastSrv > 1500) {
            c->Ready = TRUE;
            Log(c, "%u services known", c->SrvCount);
            TellTop(c);
        }
        /* The phone hangs at the first transfer after the link slept, so it is never silent that long:
           ask the device service (DMS) for its operating mode; the answer is only counted. */
        if (KEEPALIVE && c->PipeUp && c->Ready && NowMs() - c->LastAlive >= KEEPALIVE_MS - 50) {
            SRV *v = FindSrv(c, 2);
            UCHAR q[7] = {0, 0, 0, 0x2D, 0, 0, 0}; /* request, number, message 0x002D, no data */
            c->LastAlive = NowMs();
            c->Alive++;
            q[1] = (UCHAR)c->Alive;
            q[2] = (UCHAR)(c->Alive >> 8);
            if (v)
                s = RouterSend(c, R_DATA, PORT_ALIVE, v->Node, v->Port, q, sizeof q);
            if (v && c->Mode == 5 &&
                c->Online < 3) { /* the modem waits after its start until the host switches the radio on */
                static const UCHAR on[] = {0, 1, 0x80, 0x2E, 0, 4, 0, 1, 1, 0, 0};
                c->Online++;
                Log(c, "radio on: %08x", RouterSend(c, R_DATA, PORT_ALIVE, v->Node, v->Port, on, sizeof on));
            }
            if (TRACE || c->Alive == 1)
                Log(c, "keep-alive %u sent %08x, %u answered", c->Alive, v ? s : STATUS_NOT_FOUND, c->Answers);
        }
        WdfWaitLockRelease(c->Lock);
    }
    if (reg)
        LowIoctl(c, IOCTL_PIPE_UNREGISTER, NULL, 0);
    WdfWaitLockAcquire(c->Lock, NULL);
    FsReset(c);
    WdfWaitLockRelease(c->Lock);
    Log(c, "---- stop");
    if (c->Log) {
        ZwClose(c->Log);
        c->Log = NULL;
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---- requests from qcqmux.sys (passive level) ---- */
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL OnIoctl;

void OnIoctl(WDFQUEUE q, WDFREQUEST r, size_t ol, size_t il, ULONG code)
{
    CTX *c = GetCtx(WdfIoQueueGetDevice(q));
    NTSTATUS s = STATUS_SUCCESS;
    ULONG_PTR info = 0;
    void *b;
    if (code == IOCTL_PIPE_REGISTER) {
        s = WdfRequestRetrieveInputBuffer(r, sizeof(PIPE_EVENTS), &b, NULL);
        if (NT_SUCCESS(s)) {
            PIPE_EVENTS e = *(PIPE_EVENTS *)b;
            if (!e.Data || !e.Up || !e.Down)
                s = STATUS_INVALID_PARAMETER;
            else {
                WdfWaitLockAcquire(c->Lock, NULL);
                c->Top = e;
                c->TopSet = TRUE;
                Log(c, "upper driver: registered");
                c->TopUp = FALSE;
                TellTop(c);
                WdfWaitLockRelease(c->Lock);
                info = sizeof e;
            }
        }
    } else if (code == IOCTL_PIPE_UNREGISTER) {
        WdfWaitLockAcquire(c->Lock, NULL);
        c->TopSet = c->TopUp = FALSE;
        DropRx(c);
        Log(c, "upper driver: gone");
        WdfWaitLockRelease(c->Lock);
    } else if (code == IOCTL_PIPE_POLL) {
        WdfWaitLockAcquire(c->Lock, NULL);
        info = c->RxCount ? PIPE_MAX : 0;
        WdfWaitLockRelease(c->Lock);
    } else {
        WDF_REQUEST_SEND_OPTIONS o;
        WdfRequestFormatRequestUsingCurrentType(r);
        WDF_REQUEST_SEND_OPTIONS_INIT(&o, WDF_REQUEST_SEND_OPTION_SEND_AND_FORGET);
        if (WdfRequestSend(r, c->Low, &o))
            return;
        s = WdfRequestGetStatus(r);
    }
    WdfRequestCompleteWithInformation(r, s, info);
}

EVT_WDF_IO_QUEUE_IO_READ OnRead;

void OnRead(WDFQUEUE q, WDFREQUEST r, size_t len)
{
    CTX *c = GetCtx(WdfIoQueueGetDevice(q));
    void *b;
    size_t n;
    NTSTATUS s;
    ULONG_PTR info = 0;
    PKT *p = NULL;
    s = WdfRequestRetrieveOutputBuffer(r, 1, &b, &n);
    if (NT_SUCCESS(s)) {
        WdfWaitLockAcquire(c->Lock, NULL);
        if (c->RxCount) {
            p = CONTAINING_RECORD(RemoveHeadList(&c->Rx), PKT, Link);
            c->RxCount--;
        }
        WdfWaitLockRelease(c->Lock);
        if (p) {
            info = min(n, p->Len);
            RtlCopyMemory(b, p->Buf, info);
            ExFreePoolWithTag(p, TAG);
        } else
            s = PIPE_EMPTY;
    }
    WdfRequestCompleteWithInformation(r, s, info);
}

EVT_WDF_IO_QUEUE_IO_WRITE OnWrite;

void OnWrite(WDFQUEUE q, WDFREQUEST r, size_t len)
{
    CTX *c = GetCtx(WdfIoQueueGetDevice(q));
    UCHAR *b;
    size_t n;
    NTSTATUS s;
    ULONG tot, i;
    s = WdfRequestRetrieveInputBuffer(r, 6, (void **)&b, &n);
    if (!NT_SUCCESS(s)) {
        WdfRequestComplete(r, s);
        return;
    }
    tot = 1 + (b[1] | b[2] << 8);
    if (b[0] != 1 || tot < 6 || tot > n) {
        WdfRequestComplete(r, STATUS_INVALID_PARAMETER);
        return;
    }
    WdfWaitLockAcquire(c->Lock, NULL);
    if (!c->Ready)
        s = STATUS_DEVICE_NOT_READY;
    else if (!b[4])
        Control(c, b + 6, tot - 6);
    else {
        for (i = 0; i < MAX_CLI; i++)
            if (c->Cli[i].Used && c->Cli[i].Svc == b[4] && c->Cli[i].Cid == b[5])
                break;
        if (i == MAX_CLI) {
            Log(c, "no client svc %u cid %u", b[4], b[5]);
            s = STATUS_INVALID_PARAMETER;
        } else {
            if (TRACE && tot >= 13)
                Log(c, "to modem: svc %u cid %u msg %04x len %u", b[4], b[5], b[9] | b[10] << 8, tot - 6);
            /* Location service, "set engine lock" (0x003A): qcgnss asks for lock type 0 (none), this firmware only
               knows 1 none, 2 own requests, 3 network requests, 4 all, and starts locked. Send 3: the phone's own
               requests are allowed, positioning from the network stays blocked. If the modem refuses that, send 1. */
            if (b[4] == 16 && tot >= 20 && b[9] == 0x3A && !b[10] && b[13] == 1 && b[14] == 4 && !b[15] &&
                !(b[16] | b[17] | b[18] | b[19]))
                b[16] = c->LockFail ? 1 : 3;
            if (b[4] == 16)
                LogShort(c, ">", b + 6, tot - 6);
            s = RouterSend(c, R_DATA, PORT_BASE + i, c->Cli[i].Node, c->Cli[i].Port, b + 6, tot - 6);
        }
    }
    WdfWaitLockRelease(c->Lock);
    WdfRequestCompleteWithInformation(r, s, NT_SUCCESS(s) ? n : 0);
}

/* ---- service port ---- */
static ULONG UsrPort; /* every use gets a new port number, so late packets of an old transfer go nowhere */
static EX_RUNDOWN_REF UsrRun;
static CTX *volatile UsrCtx;
static WDFDEVICE UsrDev; /* UsrRun: held while a request uses UsrCtx */

static CTX *UsrEnter(WDFFILEOBJECT f, USR **u)
{
    CTX *c;
    ULONG k;
    *u = NULL;
    if (!ExAcquireRundownProtection(&UsrRun))
        return NULL;
    c = UsrCtx;
    if (!c) {
        ExReleaseRundownProtection(&UsrRun);
        return NULL;
    }
    WdfWaitLockAcquire(c->Lock, NULL);
    for (k = 0; k < MAX_USR; k++)
        if (c->Usr[k].Used && c->Usr[k].File == f)
            *u = &c->Usr[k];
    return c;
}

static void UsrLeave(CTX *c)
{
    WdfWaitLockRelease(c->Lock);
    ExReleaseRundownProtection(&UsrRun);
}

EVT_WDF_DEVICE_FILE_CREATE UsrCreate;

void UsrCreate(WDFDEVICE d, WDFREQUEST r, WDFFILEOBJECT f)
{
    USR *u;
    ULONG k;
    NTSTATUS s = STATUS_DEVICE_NOT_READY;
    CTX *c = UsrEnter(f, &u);
    if (c) {
        s = STATUS_INSUFFICIENT_RESOURCES;
        for (k = 0; k < MAX_USR; k++)
            if (!c->Usr[k].Used) {
                u = &c->Usr[k];
                RtlZeroMemory(u, sizeof *u);
                InitializeListHead(&u->Rx);
                InitializeListHead(&u->Evt);
                u->Ipc = u->Raw = u->Bound = d == IpcDev;
                u->Used = TRUE;
                u->File = f;
                u->Local = PORT_USER + (UsrPort++ & 0xFFF);
                s = STATUS_SUCCESS;
                break;
            }
        UsrLeave(c);
    }
    WdfRequestComplete(r, s);
}

EVT_WDF_FILE_CLEANUP UsrCleanup;

void UsrCleanup(WDFFILEOBJECT f)
{
    USR *u;
    CTX *c = UsrEnter(f, &u);
    if (!c)
        return;
    if (u) {
        if (u->Bound && u->Offer) {
            CTRL m = {R_DEL_SERVER, u->Svc, u->Inst, NODE_LOCAL, u->Local};
            RouterSend(c, R_DEL_SERVER, PORT_CTRL, NODE_ANY, PORT_CTRL, &m, sizeof m);
        } else if (u->Bound && (!u->Raw || (u->Ipc && u->Node)))
            SendCtrl(c, R_DEL_CLIENT, u->Node, NODE_LOCAL, u->Local);
        UsrFree(u);
    }
    UsrLeave(c);
}

EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL UsrIoctl;

void UsrIoctl(WDFQUEUE q, WDFREQUEST r, size_t ol, size_t il, ULONG code)
{
    USR *u;
    CTX *c = UsrEnter(WdfRequestGetFileObject(r), &u);
    NTSTATUS s = STATUS_DEVICE_NOT_READY;
    ULONG_PTR info = 0;
    void *b;
    size_t n;
    if (c && u) {
        if (code == IOCTL_USR_CONNECT) {
            s = WdfRequestRetrieveInputBuffer(r, 4, &b, NULL);
            if (NT_SUCCESS(s)) {
                SRV *v = c->Ready ? FindSrv(c, *(ULONG *)b) : NULL;
                if (!v)
                    s = STATUS_NOT_FOUND;
                else {
                    UsrDrop(u);
                    u->Svc = v->Svc;
                    u->Node = v->Node;
                    u->Port = v->Port;
                    u->Bound = TRUE;
                }
            }
        } else if (code == IOCTL_USR_SERVICES) {
            s = WdfRequestRetrieveOutputBuffer(r, sizeof(SRV), &b, &n);
            if (NT_SUCCESS(s)) {
                info = min(n / sizeof(SRV), c->SrvCount) * sizeof(SRV);
                RtlCopyMemory(b, c->Srv, info);
            }
        } else if (code == IOCTL_USR_EVENT && WdfRequestGetRequestorMode(r) == KernelMode) {
            s = WdfRequestRetrieveInputBuffer(r, sizeof(HANDLE), &b, NULL);
            if (NT_SUCCESS(s) && !u->Event)
                s = ObReferenceObjectByHandle(*(HANDLE *)b, EVENT_MODIFY_STATE, *ExEventObjectType, KernelMode,
                                              (void **)&u->Event, NULL);
        } else if (code == IOCTL_USR_RAW) {
            s = WdfRequestRetrieveOutputBuffer(r, 4, &b, NULL);
            if (NT_SUCCESS(s) && !c->Ready)
                s = STATUS_DEVICE_NOT_READY;
            if (NT_SUCCESS(s)) {
                UsrDrop(u);
                u->Bound = u->Raw = TRUE;
                *(ULONG *)b = u->Local;
                info = 4;
            }
        } else if (code == IOCTL_USR_ANNOUNCE) {
            s = WdfRequestRetrieveInputBuffer(r, 8, &b, NULL);
            if (NT_SUCCESS(s) && (!u->Bound || !u->Raw))
                s = STATUS_INVALID_DEVICE_STATE;
            if (NT_SUCCESS(s)) {
                CTRL m = {R_NEW_SERVER, ((ULONG *)b)[0], ((ULONG *)b)[1], NODE_LOCAL, u->Local};
                u->Svc = m.A;
                u->Inst = m.B;
                u->Offer = TRUE;
                s = RouterSend(c, R_NEW_SERVER, PORT_CTRL, NODE_ANY, PORT_CTRL, &m, sizeof m);
                Log(c, "service %u instance %x offered at port %x: %08x", m.A, m.B, m.D, s);
            }
        } else
            s = STATUS_INVALID_DEVICE_REQUEST;
    }
    if (c)
        UsrLeave(c);
    WdfRequestCompleteWithInformation(r, s, info);
}

EVT_WDF_IO_QUEUE_IO_READ UsrRead;

void UsrRead(WDFQUEUE q, WDFREQUEST r, size_t len) /* one message, or 0 bytes when none waits */
{
    USR *u;
    CTX *c = UsrEnter(WdfRequestGetFileObject(r), &u);
    NTSTATUS s = STATUS_DEVICE_NOT_READY;
    ULONG_PTR info = 0;
    void *b;
    size_t n;
    if (c && u && u->Bound) {
        s = WdfRequestRetrieveOutputBuffer(r, 1, &b, &n);
        if (NT_SUCCESS(s) && !IsListEmpty(&u->Rx)) {
            PKT *k = CONTAINING_RECORD(u->Rx.Flink, PKT, Link);
            if (k->Len > n)
                s = STATUS_BUFFER_TOO_SMALL;
            else {
                RemoveEntryList(&k->Link);
                u->Count--;
                info = k->Len;
                RtlCopyMemory(b, k->Buf, info);
                ExFreePoolWithTag(k, TAG);
            }
        }
    }
    if (c)
        UsrLeave(c);
    WdfRequestCompleteWithInformation(r, s, info);
}

EVT_WDF_IO_QUEUE_IO_WRITE UsrWrite;

void UsrWrite(WDFQUEUE q, WDFREQUEST r, size_t len)
{
    USR *u;
    CTX *c = UsrEnter(WdfRequestGetFileObject(r), &u);
    NTSTATUS s = STATUS_DEVICE_NOT_READY;
    void *b;
    size_t n = 0;
    if (c && u && u->Bound) {
        s = WdfRequestRetrieveInputBuffer(r, 7, &b, &n);
        if (NT_SUCCESS(s)) {
            ULONG *a = b, h = u->Raw ? 8 : 0;
            if (n > PIPE_MAX || n <= h)
                s = STATUS_INVALID_BUFFER_SIZE;
            else {
                if (u->Ipc) {
                    u->Node = a[0];
                    IpcLog(c, u, '>', a[0], a[1], (UCHAR *)b + h, (ULONG)n - h);
                }
                s = RouterSend(c, R_DATA, u->Local, h ? a[0] : u->Node, h ? a[1] : u->Port, (UCHAR *)b + h,
                               (ULONG)n - h);
            }
        }
    }
    if (c)
        UsrLeave(c);
    WdfRequestCompleteWithInformation(r, s, NT_SUCCESS(s) ? n : 0);
}

EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL IpcIoctl;

void IpcIoctl(WDFQUEUE q, WDFREQUEST r, size_t ol, size_t il, ULONG code)
{
    USR *u;
    CTX *c = UsrEnter(WdfRequestGetFileObject(r), &u);
    NTSTATUS s = STATUS_DEVICE_NOT_READY;
    ULONG_PTR info = 0;
    ULONG *in, *out;
    if (c && u) {
        switch (code) {
        case IOCTL_IPC_OPEN:
        case IOCTL_IPC_RESUME: /* the modem's confirm requests are answered by this driver */
        case IOCTL_IPC_CONFIRM:
            s = STATUS_SUCCESS;
            break;
        case IOCTL_IPC_CLOSE: {
            WDFREQUEST w;
            while (NT_SUCCESS(WdfIoQueueRetrieveRequestByFileObject(IpcRxQ, u->File, &w)))
                WdfRequestComplete(w, STATUS_CANCELLED);
            while (NT_SUCCESS(WdfIoQueueRetrieveRequestByFileObject(IpcEvtQ, u->File, &w)))
                WdfRequestComplete(w, STATUS_CANCELLED);
            s = STATUS_SUCCESS;
            break;
        }
        case IOCTL_IPC_LOOKUP: {
            ULONG svc, inst, mask, max, n = 0, found = 0;
            s = WdfRequestRetrieveInputBuffer(r, 16, (void **)&in, NULL);
            if (!NT_SUCCESS(s))
                break;
            svc = in[0];
            inst = in[1];
            mask = in[2];
            max = in[3];
            if (max > 256 || ol != 8 + (size_t)max * sizeof(SRV)) {
                s = STATUS_INVALID_PARAMETER;
                break;
            }
            s = WdfRequestRetrieveOutputBuffer(r, 8, (void **)&out, NULL);
            if (!NT_SUCCESS(s))
                break;
            for (ULONG pass = 0; pass < 2; pass++) /* the preferred one first */
                for (ULONG i = 0; i < c->SrvCount; i++)
                    if (c->Srv[i].Svc == svc && !((c->Srv[i].Inst ^ inst) & mask) &&
                        (&c->Srv[i] == FindSrv(c, svc)) == !pass) {
                        if (n < max)
                            ((SRV *)(out + 2))[n++] = c->Srv[i];
                        found++;
                    }
            out[0] = found;
            out[1] = n;
            s = found ? STATUS_SUCCESS : STATUS_NOT_FOUND;
            info = found ? 8 + n * sizeof(SRV) : 0;
            if (IPC_LOG)
                Log(c, "ipc %x looks for service %u instance %x mask %x max %u: %u", u->Local, svc, inst, mask, max, found);
            break;
        }
        case IOCTL_IPC_WAIT_RX:
        case IOCTL_IPC_WAIT_EVT:
        case IOCTL_IPC_EVENT:
            s = WdfRequestForwardToIoQueue(r, code == IOCTL_IPC_WAIT_RX ? IpcRxQ : IpcEvtQ);
            if (NT_SUCCESS(s)) {
                IpcKick(u);
                UsrLeave(c);
                return;
            }
            break;
        default:
            s = STATUS_INVALID_DEVICE_REQUEST;
        }
    }
    if (c)
        UsrLeave(c);
    WdfRequestCompleteWithInformation(r, s, info);
}

static void IpcStart(WDFDRIVER drv)
{
    DECLARE_CONST_UNICODE_STRING(nm, L"\\Device\\IPC");
    DECLARE_CONST_UNICODE_STRING(ln, L"\\DosDevices\\IPC");
    /* system, administrators, local service (RIL host) */
    DECLARE_CONST_UNICODE_STRING(sd, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;LS)");
    PWDFDEVICE_INIT in = WdfControlDeviceInitAllocate(drv, &sd);
    WDFDEVICE d = NULL;
    WDF_FILEOBJECT_CONFIG f;
    WDF_IO_QUEUE_CONFIG q;
    WDF_OBJECT_ATTRIBUTES a;
    if (!in)
        return;
    WdfDeviceInitSetIoType(in, WdfDeviceIoBuffered);
    WdfDeviceInitSetCharacteristics(in, FILE_DEVICE_SECURE_OPEN, TRUE);
    WDF_FILEOBJECT_CONFIG_INIT(&f, UsrCreate, NULL, UsrCleanup);
    WdfDeviceInitSetFileObjectConfig(in, &f, WDF_NO_OBJECT_ATTRIBUTES);
    if (!NT_SUCCESS(WdfDeviceInitAssignName(in, &nm))) {
        WdfDeviceInitFree(in);
        return;
    }
    WDF_OBJECT_ATTRIBUTES_INIT(&a);
    a.ExecutionLevel = WdfExecutionLevelPassive;
    if (!NT_SUCCESS(WdfDeviceCreate(&in, &a, &d))) {
        if (in)
            WdfDeviceInitFree(in);
        return;
    }
    WDF_IO_QUEUE_CONFIG_INIT(&q, WdfIoQueueDispatchManual);
    if (!NT_SUCCESS(WdfIoQueueCreate(d, &q, WDF_NO_OBJECT_ATTRIBUTES, &IpcRxQ)) ||
        !NT_SUCCESS(WdfIoQueueCreate(d, &q, WDF_NO_OBJECT_ATTRIBUTES, &IpcEvtQ))) {
        WdfObjectDelete(d);
        return;
    }
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&q, WdfIoQueueDispatchParallel);
    q.EvtIoDeviceControl = IpcIoctl;
    q.EvtIoRead = UsrRead;
    q.EvtIoWrite = UsrWrite;
    if (!NT_SUCCESS(WdfDeviceCreateSymbolicLink(d, &ln)) ||
        !NT_SUCCESS(WdfIoQueueCreate(d, &q, WDF_NO_OBJECT_ATTRIBUTES, NULL))) {
        WdfObjectDelete(d);
        return;
    }
    IpcDev = d;
    WdfControlFinishInitializing(d);
}

/* Windows shuts down or restarts (called before any device loses its power): the modem leaves the network and saves its
 * settings first, as a phone does when it is switched off. */
static EVT_WDF_DEVICE_SHUTDOWN_NOTIFICATION UsrShutdown;

static void UsrShutdown(WDFDEVICE d)
{
    static const UCHAR low[] = {0, 1, 0x81, 0x2E, 0, 4, 0, 1, 1, 0, 1}; /* device service: operating mode 1 = low power */
    CTX *c = UsrCtx;
    LARGE_INTEGER t;
    SRV *v;
    NTSTATUS s = STATUS_DEVICE_NOT_READY;
    ULONG k;
    UNREFERENCED_PARAMETER(d);
    if (!c || !c->PipeUp || !c->Ready)
        return;
    WdfWaitLockAcquire(c->Lock, NULL);
    c->Online = 3;
    if ((v = FindSrv(c, 2)) != NULL)
        s = RouterSend(c, R_DATA, PORT_ALIVE, v->Node, v->Port, low, sizeof low);
    c->LastAlive = 0; /* ask for the mode at once */
    KeSetEvent(&c->EvData, IO_NO_INCREMENT, FALSE);
    WdfWaitLockRelease(c->Lock);
    t.QuadPart = -50 * 10000LL;
    for (k = 0; NT_SUCCESS(s) && k < 60 && c->Mode != 1; k++)
        KeDelayExecutionThread(KernelMode, FALSE, &t);
    Log(c, "shutdown: radio off sent %08x, mode %u after %u ms", s, c->Mode, k * 50);
}

static void UsrStart(WDFDRIVER drv, CTX *c)
{
    DECLARE_CONST_UNICODE_STRING(nm, L"\\Device\\QcIpcMux");
    DECLARE_CONST_UNICODE_STRING(ln, L"\\DosDevices\\QcIpcMux");
    PWDFDEVICE_INIT in;
    WDFDEVICE d = NULL;
    WDF_FILEOBJECT_CONFIG f;
    WDF_IO_QUEUE_CONFIG q;
    WDF_OBJECT_ATTRIBUTES a;
    if (UsrDev)
        return;
    in = WdfControlDeviceInitAllocate(drv, &SDDL_DEVOBJ_SYS_ALL_ADM_ALL);
    if (!in)
        return;
    WdfDeviceInitSetIoType(in, WdfDeviceIoBuffered);
    WdfDeviceInitSetCharacteristics(in, FILE_DEVICE_SECURE_OPEN, TRUE);
    WDF_FILEOBJECT_CONFIG_INIT(&f, UsrCreate, NULL, UsrCleanup);
    WdfDeviceInitSetFileObjectConfig(in, &f, WDF_NO_OBJECT_ATTRIBUTES);
    WdfControlDeviceInitSetShutdownNotification(in, UsrShutdown, WdfDeviceShutdown);
    if (!NT_SUCCESS(WdfDeviceInitAssignName(in, &nm))) {
        WdfDeviceInitFree(in);
        return;
    }
    WDF_OBJECT_ATTRIBUTES_INIT(&a);
    a.ExecutionLevel = WdfExecutionLevelPassive;
    if (!NT_SUCCESS(WdfDeviceCreate(&in, &a, &d))) {
        if (in)
            WdfDeviceInitFree(in);
        return;
    }
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&q, WdfIoQueueDispatchParallel);
    q.EvtIoDeviceControl = UsrIoctl;
    q.EvtIoRead = UsrRead;
    q.EvtIoWrite = UsrWrite;
    if (!NT_SUCCESS(WdfDeviceCreateSymbolicLink(d, &ln)) ||
        !NT_SUCCESS(WdfIoQueueCreate(d, &q, WDF_NO_OBJECT_ATTRIBUTES, NULL))) {
        WdfObjectDelete(d);
        return;
    }
    UsrDev = d;
    UsrCtx = c;
    ExReInitializeRundownProtection(&UsrRun);
    WdfControlFinishInitializing(d);
    IpcStart(drv);
}

static void UsrStop(CTX *c)
{
    if (UsrCtx != c)
        return;
    ExWaitForRundownProtectionRelease(&UsrRun);
    UsrCtx = NULL; /* no request is inside and none gets in any more */
    WdfWaitLockAcquire(c->Lock, NULL);
    for (ULONG k = 0; k < MAX_USR; k++) {
        UsrFree(&c->Usr[k]);
    }
    WdfWaitLockRelease(c->Lock);
    if (IpcDev) {
        WDFDEVICE d = IpcDev;
        IpcDev = NULL;
        WdfObjectDelete(d);
    }
    if (UsrDev) {
        WDFDEVICE d = UsrDev;
        UsrDev = NULL;
        WdfObjectDelete(d);
    }
}

/* ---- device ---- */
static void StopThread(CTX *c)
{
    DspStop(c);
    if (c->Lock)
        UsrStop(c);
    if (c->WatchThread) {
        KeSetEvent(&c->EvWatchStop, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(c->WatchThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(c->WatchThread);
        c->WatchThread = NULL;
    }
    if (!c->Thread)
        return;
    KeSetEvent(&c->EvStop, IO_NO_INCREMENT, FALSE);
    KeWaitForSingleObject(c->Thread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(c->Thread);
    c->Thread = NULL;
}

EVT_WDF_DEVICE_SELF_MANAGED_IO_INIT OnStart;

NTSTATUS OnStart(WDFDEVICE d)
{
    CTX *c = GetCtx(d);
    HANDLE h;
    NTSTATUS s;
    OBJECT_ATTRIBUTES oa;
    UsrStart(WdfDeviceGetDriver(d), c);
    KeClearEvent(&c->EvStop);
    KeInitializeEvent(&c->EvWatchStop, NotificationEvent, FALSE);
    PortMap(c);
    InitializeObjectAttributes(&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    s = PsCreateSystemThread(&h, THREAD_ALL_ACCESS, &oa, NULL, NULL, Worker, c);
    if (!NT_SUCCESS(s))
        return s;
    DspStart(c);
    ObReferenceObjectByHandle(h, THREAD_ALL_ACCESS, NULL, KernelMode, (void **)&c->Thread, NULL);
    ZwClose(h);
    if (NT_SUCCESS(PsCreateSystemThread(&h, THREAD_ALL_ACCESS, &oa, NULL, NULL, Watcher, c))) {
        ObReferenceObjectByHandle(h, THREAD_ALL_ACCESS, NULL, KernelMode, (void **)&c->WatchThread, NULL);
        ZwClose(h);
    }
    return STATUS_SUCCESS;
}

/* Power goes down (shutdown, restart): stop talking to the modem before MhiHost switches the link off. Taking the lock waits
 * for a transfer that is under way. */
EVT_WDF_DEVICE_SELF_MANAGED_IO_SUSPEND OnSuspend;

NTSTATUS OnSuspend(WDFDEVICE d)
{
    CTX *c = GetCtx(d);
    if (c->WatchThread) { /* it reads the port's registers: without power that stops the whole phone */
        KeSetEvent(&c->EvWatchStop, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(c->WatchThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(c->WatchThread);
        c->WatchThread = NULL;
    }
    WdfWaitLockAcquire(c->Lock, NULL);
    c->Quiet = TRUE;
    WdfWaitLockRelease(c->Lock);
    Log(c, "quiet");
    return STATUS_SUCCESS;
}

EVT_WDF_DEVICE_SELF_MANAGED_IO_RESTART OnRestart;

NTSTATUS OnRestart(WDFDEVICE d)
{
    GetCtx(d)->Quiet = FALSE;
    return STATUS_SUCCESS;
}

EVT_WDF_DEVICE_SELF_MANAGED_IO_FLUSH OnFlush;

void OnFlush(WDFDEVICE d)
{
    StopThread(GetCtx(d));
}

EVT_WDF_OBJECT_CONTEXT_CLEANUP OnCleanup;

void OnCleanup(WDFOBJECT o)
{
    CTX *c = GetCtx(o);
    StopThread(c);
    PortUnmap(c);
    if (c->Rx.Flink)
        DropRx(c);
    if (c->RxBuf) {
        ExFreePoolWithTag(c->RxBuf, TAG);
        c->RxBuf = NULL;
    }
    if (c->FsBuf) {
        ExFreePoolWithTag(c->FsBuf, TAG);
        c->FsBuf = NULL;
    }
}

EVT_WDF_DRIVER_DEVICE_ADD OnAdd;

NTSTATUS OnAdd(WDFDRIVER drv, PWDFDEVICE_INIT in)
{
    WDF_OBJECT_ATTRIBUTES a;
    WDFDEVICE d;
    CTX *c;
    NTSTATUS s;
    WDF_IO_QUEUE_CONFIG q;
    WDF_PNPPOWER_EVENT_CALLBACKS p;
    WdfFdoInitSetFilter(in);
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&p);
    p.EvtDeviceSelfManagedIoInit = OnStart;
    p.EvtDeviceSelfManagedIoSuspend = OnSuspend;
    p.EvtDeviceSelfManagedIoRestart = OnRestart;
    p.EvtDeviceSelfManagedIoFlush = OnFlush;
    WdfDeviceInitSetPnpPowerEventCallbacks(in, &p);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a, CTX);
    a.EvtCleanupCallback = OnCleanup;
    s = WdfDeviceCreate(&in, &a, &d);
    if (!NT_SUCCESS(s))
        return s;
    c = GetCtx(d);
    c->Dev = d;
    c->Low = WdfDeviceGetIoTarget(d);
    InitializeListHead(&c->Rx);
    InitializeListHead(&c->Ctl);
    KeInitializeEvent(&c->EvData, SynchronizationEvent, FALSE);
    KeInitializeEvent(&c->EvUp, SynchronizationEvent, FALSE);
    KeInitializeEvent(&c->EvDown, SynchronizationEvent, FALSE);
    KeInitializeEvent(&c->EvCtl, SynchronizationEvent, FALSE);
    KeInitializeEvent(&c->EvStop, NotificationEvent, FALSE);
    c->RxBuf = ExAllocatePool2(POOL_FLAG_NON_PAGED, PIPE_MAX, TAG);
    if (!c->RxBuf)
        return STATUS_INSUFFICIENT_RESOURCES;
    c->FsBuf = ExAllocatePool2(POOL_FLAG_NON_PAGED, PIPE_MAX, TAG);
    WDF_OBJECT_ATTRIBUTES_INIT(&a);
    a.ParentObject = d;
    s = WdfWaitLockCreate(&a, &c->Lock);
    if (!NT_SUCCESS(s))
        return s;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&q, WdfIoQueueDispatchParallel);
    q.PowerManaged = WdfFalse;
    q.EvtIoDeviceControl = OnIoctl;
    q.EvtIoRead = OnRead;
    q.EvtIoWrite = OnWrite;
    WDF_OBJECT_ATTRIBUTES_INIT(&a);
    a.ExecutionLevel = WdfExecutionLevelPassive;
    return WdfIoQueueCreate(d, &q, &a, NULL);
}

DRIVER_INITIALIZE DriverEntry;

NTSTATUS DriverEntry(PDRIVER_OBJECT o, PUNICODE_STRING r)
{
    WDF_DRIVER_CONFIG c;
    WDF_DRIVER_CONFIG_INIT(&c, OnAdd);
    ExInitializeRundownProtection(&UsrRun);
    ExWaitForRundownProtectionRelease(&UsrRun); /* closed until a device starts */
    return WdfDriverCreate(o, r, WDF_NO_OBJECT_ATTRIBUTES, &c, WDF_NO_HANDLE);
}
