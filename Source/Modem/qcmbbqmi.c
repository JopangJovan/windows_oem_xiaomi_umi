/*
 * qcmbbqmi - MBIM service for Qualcomm's unmodified qcmbbnetadapter.sys on a modem that offers only QMI.
 *
 * Qualcomm's adapter driver takes MBIM control messages from Windows and sends them over MHI channels 12/13. The
 * firmware of this phone's SDX55 does not answer there. This lower filter wraps the bus interface that the adapter asks
 * for: channels 12/13 end here and are translated to QMI (service port of qcipcmux.sys); all other channels (data:
 * 100/101) go to MhiHost unchanged. It also starts the SIM application, which this modem leaves to the main system.
 * This is an independent open driver of the UMI project. It is not made or supported by Qualcomm.
 *
 * The log has message numbers, sizes and status codes only: no identities, numbers, PINs, addresses or SMS contents.
 */
#include <ntddk.h>
#include <ntstrsafe.h>
#include <wdf.h>

NTSYSAPI NTSTATUS NTAPI ZwCreateEvent(HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *, EVENT_TYPE, BOOLEAN);

#define TAG           'iQbM'
#define IOCTL_CONNECT CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_EVENT   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x805, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* ---- the bus interface of MhiHost, as qcmbbnetadapter uses it ---- */
static const GUID BusGuid = {0x3e3277fb, 0x72ae, 0x4e87, {0x8b, 0x1e, 0x08, 0x60, 0x81, 0xe4, 0x95, 0x96}};

typedef struct {
    void *Channel;
    ULONGLONG Dma;
    ULONG Length, Flag;
    ULONGLONG Reserved;
    void *Context;
} BUS_PACKET;

typedef struct {
    void *Context;
    ULONGLONG Dma;
    ULONG Length, Status;
} BUS_DONE;

typedef void (*BUS_XFER_CB)(BUS_DONE *);
typedef void (*BUS_STOP_CB)(void *);
typedef ULONG (*BUS_OPEN)(void **, ULONG, void *, BUS_XFER_CB, void *, void *, void *);
typedef ULONG (*BUS_QUEUE)(BUS_PACKET *);
typedef ULONG (*BUS_STOP)(void *, BUS_STOP_CB, void *);
typedef ULONG (*BUS_CLOSE)(void *);

typedef struct {
    INTERFACE Head;     /* 00 */
    void *F20, *F28;    /* device handle, DMA adapter */
    BUS_OPEN Open;      /* 30 */
    BUS_QUEUE Queue;    /* 38 */
    void *F40, *F48;
    BUS_STOP Stop;      /* 50 */
    void *F58, *F60;    /* modem state, version */
    BUS_CLOSE Close;    /* 68 */
    void *F70, *F78, *F80, *F88;
} BUS;

C_ASSERT(sizeof(BUS) == 0x90);

#define CH_TX     12
#define CH_RX     13
#define CTL_MAX   0x1000 /* size of one control transfer */
#define NODE_VA   0x60   /* the adapter's packet context: virtual address of the buffer */
#define RXBUFS    32
#define MSG_MAX   0x8000

/* ---- MBIM ---- */
#define M_OPEN        1u
#define M_CLOSE       2u
#define M_COMMAND     3u
#define M_DONE        0x80000000u
#define M_ERROR       0x80000004u
#define M_INDICATE    0x80000007u
#define CMD_HEAD      0x30
#define IND_HEAD      0x2C
#define S_OK          0u
#define S_BUSY        1u
#define S_FAILURE     2u
#define S_NO_SIM      3u
#define S_PIN         5u
#define S_NO_NETWORK  7u
#define S_UNSUPPORTED 9u
#define S_MAX_CONTEXT 13u
#define S_NOT_READY   14u
#define S_NO_CONTEXT  16u
#define S_PARAMETER   21u
#define S_SMS_INDEX   30u

static const UCHAR SvcBasic[16] = {0xa2, 0x89, 0xcc, 0x33, 0xbc, 0xbb, 0x8b, 0x4f,
                                   0xb6, 0xb0, 0x13, 0x3e, 0xc2, 0xaa, 0xe6, 0xdf};
static const UCHAR SvcSms[16] = {0x53, 0x3f, 0xbe, 0xeb, 0x14, 0xfe, 0x44, 0x67,
                                 0x9f, 0x90, 0x33, 0xa2, 0x23, 0xe5, 0x6c, 0x3f};
/* Qualcomm's own question for the data format, sent by qcmbbnetadapter before anything else */
static const UCHAR SvcFormat[16] = {0xcf, 0xd4, 0x97, 0xea, 0xf0, 0xae, 0x4f, 0x71,
                                    0x9a, 0xca, 0x14, 0x26, 0x6e, 0xae, 0xf1, 0x98};
static const UCHAR CtxInternet[16] = {0x7e, 0x5e, 0x2a, 0x7e, 0x4e, 0x6f, 0x72, 0x72,
                                      0x73, 0x6b, 0x65, 0x6e, 0x7e, 0x5e, 0x2a, 0x7e};

enum {
    CID_CAPS = 1, CID_READY, CID_RADIO, CID_PIN, CID_PINLIST, CID_HOME, CID_PREFERRED, CID_VISIBLE, CID_REGISTER,
    CID_PACKET, CID_SIGNAL, CID_CONNECT, CID_CONTEXTS, CID_IP = 15, CID_SERVICES, CID_SUBSCRIBE = 19, CID_STATS,
    CID_IDLE, CID_EMERGENCY
};
enum { SMS_CONFIG = 1, SMS_READ, SMS_SEND, SMS_DELETE, SMS_STORE };

/* ---- QMI ---- */
#define Q_WDS 1
#define Q_DMS 2
#define CLASS_5G_NSA 0x40u /* LTE with 5G added */
#define CLASS_5G_SA  0x80u /* 5G alone */
#define Q_NAS 3
#define Q_WMS 5
#define Q_UIM 11
#define Q_WDA 26

typedef struct {
    LIST_ENTRY Link;
    ULONG Len;
    UCHAR B[1];
} PKT;

typedef struct {
    HANDLE H;
    ULONG Svc;
    USHORT Txn;
} CLI;

typedef struct {
    UCHAR B[1024];
    ULONG N;
} TLVS;

#define MAX_SES 4

typedef struct {
    CLI C[2];        /* IPv4, IPv6 */
    ULONG Handle[2]; /* packet data handles */
    UCHAR Want, Tried, Got;
    BOOLEAN Busy;
    ULONG Tid, Error;
    TLVS Dial;
} SES;

enum { WAIT_NONE, WAIT_CONNECT, WAIT_SCAN, WAIT_SEND };

typedef struct {
    ULONG Kind, Tid, Ses, Fam;
    CLI *C;
    USHORT Txn;
    LONGLONG Until;
} WAITER;

#define MAX_WAIT 8

static struct {
    /* bus side */
    BUS Bus;
    KSPIN_LOCK Lock; /* Host, Rx* */
    LIST_ENTRY Host;
    BUS_PACKET Rx[RXBUFS];
    ULONG RxHead, RxCount;
    BUS_XFER_CB TxCb, RxCb;
    KMUTEX RxBusy; /* held while a buffer is given back */
    LIST_ENTRY Out;
    KEVENT EvStop, EvHost, EvRx;
    PKEVENT EvQmi; /* set by qcipcmux.sys when a message waits */
    HANDLE EvQmiHandle;
    PKTHREAD Thread;
    LONG InUse;
    HANDLE Log;
    ULONG Lines;
    /* modem side */
    CLI Dms, Nas, Uim, Wms;
    BOOLEAN Up, Lost, Opened, WmsUp;
    LONGLONG OpenSince, NextTry, NextSim, NextSignal, NextWms;
    ULONG OpenTid;
    BOOLEAN OpenWait, AskSim, AskReg, AskSignal;
    UCHAR Rd[0x2000], Ans[0x2000];
    ULONG AnsLen;
    LIST_ENTRY Later; /* indications that came while an answer was awaited */
    WAITER W[MAX_WAIT];
    SES S[MAX_SES];
    /* state */
    char Imei[20], Imsi[20], Iccid[24], Rev[64], Smsc[24];
    ULONG Ready, MncLen;
    UCHAR App, Pin, PinTries, PukTries, Radio;
    ULONG RegState, Attached, Class, RegMode, Rssi;
    ULONG Rsrp, Snr; /* LTE, in the units of MBIM; 0 = not known */
    USHORT Mcc, Mnc;
    char Net[40];
    UCHAR Msg[MSG_MAX];
} G;

/* Rx buffers are channel handles of the adapter, so any address of ours is a unique handle. */
#define H_TX ((void *)&G.TxCb)
#define H_RX ((void *)&G.RxCb)

static LONGLONG NowMs(void)
{
    return (LONGLONG)(KeQueryInterruptTime() / 10000);
}

static void Log(const char *fmt, ...)
{
    char b[200];
    size_t n;
    va_list a;
    IO_STATUS_BLOCK io;
    if (!G.Log || G.Lines >= 20000)
        return;
    G.Lines++;
    RtlStringCbPrintfA(b, sizeof b, "%8lld ", NowMs());
    RtlStringCbLengthA(b, sizeof b, &n);
    va_start(a, fmt);
    RtlStringCbVPrintfA(b + n, sizeof b - n - 2, fmt, a);
    va_end(a);
    RtlStringCbCatA(b, sizeof b, "\r\n");
    RtlStringCbLengthA(b, sizeof b, &n);
    ZwWriteFile(G.Log, NULL, NULL, NULL, &io, b, (ULONG)n, NULL, NULL);
}

static USHORT R16(const void *p)
{
    USHORT v;
    RtlCopyMemory(&v, p, 2);
    return v;
}

static ULONG R32(const void *p)
{
    ULONG v;
    RtlCopyMemory(&v, p, 4);
    return v;
}

static void W32(void *p, ULONG v)
{
    RtlCopyMemory(p, &v, 4);
}

static PKT *NewPkt(const void *p, ULONG n)
{
    PKT *k = ExAllocatePool2(POOL_FLAG_NON_PAGED, FIELD_OFFSET(PKT, B) + n, TAG);
    if (k) {
        k->Len = n;
        RtlCopyMemory(k->B, p, n);
    }
    return k;
}

static void FreeList(LIST_ENTRY *l)
{
    while (!IsListEmpty(l))
        ExFreePoolWithTag(CONTAINING_RECORD(RemoveHeadList(l), PKT, Link), TAG);
}

/* ================ bus side ================ */
static ULONG BusOpen(void **h, ULONG ch, void *dev, BUS_XFER_CB cb, void *ctx, void *ev, void *evctx)
{
    ch &= 0xFF;
    if (ch == CH_TX) {
        G.TxCb = cb;
        *h = H_TX;
        return 0;
    }
    if (ch == CH_RX) {
        G.RxCb = cb;
        *h = H_RX;
        return 0;
    }
    return G.Bus.Open(h, ch, dev, cb, ctx, ev, evctx);
}

static ULONG BusQueue(BUS_PACKET *p)
{
    KIRQL q;
    if (p->Channel == H_TX) {
        BUS_DONE d = {p->Context, p->Dma, p->Length, 0};
        PKT *k = p->Length && p->Length <= CTL_MAX ? NewPkt(*(void **)((UCHAR *)p->Context + NODE_VA), p->Length) : NULL;
        if (!k)
            return 1;
        KeAcquireSpinLock(&G.Lock, &q);
        InsertTailList(&G.Host, &k->Link);
        KeReleaseSpinLock(&G.Lock, q);
        G.TxCb(&d);
        KeSetEvent(&G.EvHost, IO_NO_INCREMENT, FALSE);
        return 0;
    }
    if (p->Channel == H_RX) {
        ULONG r = 1;
        KeAcquireSpinLock(&G.Lock, &q);
        if (G.RxCount < RXBUFS) {
            G.Rx[(G.RxHead + G.RxCount++) % RXBUFS] = *p;
            r = 0;
        }
        KeReleaseSpinLock(&G.Lock, q);
        KeSetEvent(&G.EvRx, IO_NO_INCREMENT, FALSE);
        return r;
    }
    return G.Bus.Queue(p);
}

static ULONG BusStop(void *h, BUS_STOP_CB cb, void *ctx)
{
    KIRQL q;
    if (h != H_TX && h != H_RX)
        return G.Bus.Stop(h, cb, ctx);
    if (h == H_RX) {
        KeWaitForSingleObject(&G.RxBusy, Executive, KernelMode, FALSE, NULL);
        KeAcquireSpinLock(&G.Lock, &q);
        G.RxCount = 0;
        KeReleaseSpinLock(&G.Lock, q);
        KeReleaseMutex(&G.RxBusy, FALSE);
    }
    if (cb)
        cb(ctx);
    return 0;
}

static ULONG BusClose(void *h)
{
    if (h == H_TX || h == H_RX) {
        if (h == H_RX)
            BusStop(h, NULL, NULL);
        return 0;
    }
    return G.Bus.Close(h);
}

/* gives one waiting message to the adapter; FALSE = no buffer free */
static BOOLEAN Deliver(PKT *k)
{
    BUS_PACKET p;
    KIRQL q;
    BOOLEAN ok = FALSE;
    KeWaitForSingleObject(&G.RxBusy, Executive, KernelMode, FALSE, NULL);
    KeAcquireSpinLock(&G.Lock, &q);
    if (G.RxCount) {
        p = G.Rx[G.RxHead];
        G.RxHead = (G.RxHead + 1) % RXBUFS;
        G.RxCount--;
        ok = TRUE;
    }
    KeReleaseSpinLock(&G.Lock, q);
    if (ok) {
        BUS_DONE d = {p.Context, p.Dma, k->Len, 0};
        RtlCopyMemory(*(void **)((UCHAR *)p.Context + NODE_VA), k->B, k->Len);
        G.RxCb(&d);
    }
    KeReleaseMutex(&G.RxBusy, FALSE);
    return ok;
}

static void Flush(void)
{
    while (!IsListEmpty(&G.Out)) {
        PKT *k = CONTAINING_RECORD(G.Out.Flink, PKT, Link);
        if (!Deliver(k))
            break;
        RemoveEntryList(&k->Link);
        ExFreePoolWithTag(k, TAG);
    }
}

/* ================ MBIM messages to Windows ================ */
/* A message is built in G.Msg: Info() starts it, Put() adds to the fixed part, Tail() adds variable data. */
typedef struct {
    ULONG Head, N;
} MSG;

static UCHAR *InfoPtr(MSG *m, ULONG o)
{
    return G.Msg + m->Head + o;
}

static MSG Info(ULONG head, ULONG fixed)
{
    MSG m = {head, fixed};
    RtlZeroMemory(G.Msg, head + fixed);
    return m;
}

static void Set(MSG *m, ULONG o, ULONG v)
{
    W32(InfoPtr(m, o), v);
}

/* adds data at the end and returns its offset (0 = nothing added) */
static ULONG Tail(MSG *m, const void *p, ULONG n)
{
    ULONG o = (m->N + 3) & ~3u;
    if (!n || m->Head + o + n + 4 > MSG_MAX)
        return 0;
    RtlZeroMemory(InfoPtr(m, m->N), o - m->N + n + 4);
    if (p)
        RtlCopyMemory(InfoPtr(m, o), p, n);
    m->N = (o + n + 3) & ~3u;
    return o;
}

/* text field: offset and size at o, characters at the end; base = start of the structure that holds the field */
static void Text(MSG *m, ULONG base, ULONG o, const char *s)
{
    USHORT w[64];
    ULONG n = 0, at;
    while (s[n] && n < 64) {
        w[n] = (UCHAR)s[n];
        n++;
    }
    at = Tail(m, w, n * 2);
    if (at) {
        Set(m, base + o, at - base);
        Set(m, base + o + 4, n * 2);
    }
}

static void Raw(ULONG len)
{
    PKT *k;
    ULONG total = 1, i, room = CTL_MAX - 20;
    if (len <= CTL_MAX) {
        k = NewPkt(G.Msg, len);
        if (k)
            InsertTailList(&G.Out, &k->Link);
    } else {
        total = (len - 20 + room - 1) / room;
        for (i = 0; i < total; i++) {
            ULONG part = min(room, len - 20 - i * room);
            UCHAR *b;
            k = ExAllocatePool2(POOL_FLAG_NON_PAGED, FIELD_OFFSET(PKT, B) + 20 + part, TAG);
            if (!k)
                break;
            b = k->B;
            k->Len = 20 + part;
            RtlCopyMemory(b, G.Msg, 12);
            W32(b + 4, k->Len);
            W32(b + 12, total);
            W32(b + 16, i);
            RtlCopyMemory(b + 20, G.Msg + 20 + i * room, part);
            InsertTailList(&G.Out, &k->Link);
        }
    }
    Flush();
}

static void Simple(ULONG type, ULONG tid, ULONG status)
{
    W32(G.Msg, type);
    W32(G.Msg + 4, 16);
    W32(G.Msg + 8, tid);
    W32(G.Msg + 12, status);
    Raw(16);
}

static const UCHAR *Service; /* of the command being answered */

static void Done(const UCHAR *svc, ULONG cid, ULONG tid, ULONG status, MSG *m)
{
    ULONG n = m ? m->N : 0;
    W32(G.Msg, M_COMMAND | M_DONE);
    W32(G.Msg + 4, CMD_HEAD + n);
    W32(G.Msg + 8, tid);
    W32(G.Msg + 12, 1);
    W32(G.Msg + 16, 0);
    RtlCopyMemory(G.Msg + 20, svc, 16);
    W32(G.Msg + 0x24, cid);
    W32(G.Msg + 0x28, status);
    W32(G.Msg + 0x2C, n);
    Log("-> %s %u status %u size %u", svc == SvcSms ? "SMS" : "basic", cid, status, n);
    Raw(CMD_HEAD + n);
}

static void Indicate(const UCHAR *svc, ULONG cid, MSG *m)
{
    if (!G.Opened)
        return;
    W32(G.Msg, M_INDICATE);
    W32(G.Msg + 4, IND_HEAD + m->N);
    W32(G.Msg + 8, 0);
    W32(G.Msg + 12, 1);
    W32(G.Msg + 16, 0);
    RtlCopyMemory(G.Msg + 20, svc, 16);
    W32(G.Msg + 0x24, cid);
    W32(G.Msg + 0x28, m->N);
    Log("=> %s %u size %u", svc == SvcSms ? "SMS" : "basic", cid, m->N);
    Raw(IND_HEAD + m->N);
}

/* ================ QMI ================ */
static void Close(CLI *c)
{
    ULONG i;
    if (c->H)
        ZwClose(c->H);
    c->H = NULL;
    for (i = 0; i < MAX_WAIT; i++)
        if (G.W[i].C == c)
            G.W[i].Kind = WAIT_NONE;
}

static BOOLEAN Open(CLI *c, ULONG svc)
{
    UNICODE_STRING nm = RTL_CONSTANT_STRING(L"\\DosDevices\\QcIpcMux");
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io;
    NTSTATUS s;
    if (c->H)
        return TRUE;
    InitializeObjectAttributes(&oa, &nm, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    s = ZwCreateFile(&c->H, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, &oa, &io, NULL, FILE_ATTRIBUTE_NORMAL,
                     FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(s)) {
        c->H = NULL;
        return FALSE;
    }
    c->Svc = svc;
    s = ZwDeviceIoControlFile(c->H, NULL, NULL, NULL, &io, IOCTL_CONNECT, &svc, 4, NULL, 0);
    if (NT_SUCCESS(s))
        s = ZwDeviceIoControlFile(c->H, NULL, NULL, NULL, &io, IOCTL_EVENT, &G.EvQmiHandle, sizeof G.EvQmiHandle, NULL,
                                  0);
    if (!NT_SUCCESS(s)) {
        ZwClose(c->H);
        c->H = NULL;
    }
    return c->H != NULL;
}

static void Add(TLVS *t, UCHAR id, const void *p, ULONG n)
{
    if (t->N + 3 + n > sizeof t->B)
        return;
    t->B[t->N] = id;
    t->B[t->N + 1] = (UCHAR)n;
    t->B[t->N + 2] = (UCHAR)(n >> 8);
    RtlCopyMemory(t->B + t->N + 3, p, n);
    t->N += 3 + n;
}

static void Add8(TLVS *t, UCHAR id, UCHAR v)
{
    Add(t, id, &v, 1);
}

static void Add32(TLVS *t, UCHAR id, ULONG v)
{
    Add(t, id, &v, 4);
}

static const UCHAR *Tlv(const UCHAR *m, ULONG len, UCHAR id, ULONG need, ULONG *n)
{
    ULONG o = 7;
    while (m && o + 3 <= len) {
        ULONG k = R16(m + o + 1);
        if (o + 3 + k > len)
            break;
        if (m[o] == id) {
            if (n)
                *n = k;
            return k >= need ? m + o + 3 : NULL;
        }
        o += 3 + k;
    }
    return NULL;
}

/* 0 = success, 0xFFFF = no answer, else the QMI error */
static ULONG Result(const UCHAR *m, ULONG len)
{
    const UCHAR *r = Tlv(m, len, 2, 4, NULL);
    return !r ? 0xFFFF : R16(r) ? R16(r + 2) : 0;
}

static USHORT Send(CLI *c, USHORT msg, const TLVS *t)
{
    UCHAR b[7 + sizeof t->B];
    ULONG n = t ? t->N : 0;
    IO_STATUS_BLOCK io;
    if (!c->H)
        return 0;
    if (!++c->Txn)
        c->Txn = 1;
    b[0] = 0;
    RtlCopyMemory(b + 1, &c->Txn, 2);
    RtlCopyMemory(b + 3, &msg, 2);
    b[5] = (UCHAR)n;
    b[6] = (UCHAR)(n >> 8);
    if (n)
        RtlCopyMemory(b + 7, t->B, n);
    if (!NT_SUCCESS(ZwWriteFile(c->H, NULL, NULL, NULL, &io, b, 7 + n, NULL, NULL)))
        return 0;
    return c->Txn;
}

static ULONG ReadOne(CLI *c) /* into G.Rd; 0 = nothing waits */
{
    IO_STATUS_BLOCK io = {0};
    if (!c->H)
        return 0;
    if (!NT_SUCCESS(ZwReadFile(c->H, NULL, NULL, NULL, &io, G.Rd, sizeof G.Rd, NULL, NULL))) {
        G.Lost = TRUE; /* the modem restarted */
        return 0;
    }
    return io.Information >= 7 ? (ULONG)io.Information : 0;
}

/* asks and waits; the answer is in G.Ans / G.AnsLen until the next question. Returns Result(). */
static ULONG Ask(CLI *c, USHORT msg, const TLVS *t, ULONG ms)
{
    LONGLONG end = NowMs() + ms;
    USHORT txn = Send(c, msg, t);
    ULONG n, r = 0xFFFF;
    G.AnsLen = 0;
    while (txn && NowMs() < end) {
        LARGE_INTEGER to;
        while ((n = ReadOne(c)) != 0) {
            if ((G.Rd[0] & 2) && R16(G.Rd + 1) == txn) {
                RtlCopyMemory(G.Ans, G.Rd, n);
                G.AnsLen = n;
                r = Result(G.Ans, n);
                txn = 0;
                break;
            }
            PKT *k = ExAllocatePool2(POOL_FLAG_NON_PAGED, FIELD_OFFSET(PKT, B) + sizeof c + n, TAG);
            if (k) {
                k->Len = n;
                RtlCopyMemory(k->B, &c, sizeof c);
                RtlCopyMemory(k->B + sizeof c, G.Rd, n);
                InsertTailList(&G.Later, &k->Link);
            }
        }
        if (!txn)
            break;
        to.QuadPart = -200 * 10000LL;
        KeWaitForSingleObject(G.EvQmi, Executive, KernelMode, FALSE, &to);
        if (KeReadStateEvent(&G.EvStop))
            break;
    }
    KeSetEvent(G.EvQmi, IO_NO_INCREMENT, FALSE); /* messages of other services may have come meanwhile */
    if (r)
        Log("service %u message %x: error %x", c->Svc, msg, r);
    return r;
}

static const UCHAR *AnsTlv(UCHAR id, ULONG need, ULONG *n)
{
    return Tlv(G.Ans, G.AnsLen, id, need, n);
}

static void Remember(ULONG kind, CLI *c, USHORT txn, ULONG tid, ULONG ses, ULONG fam, ULONG ms)
{
    ULONG i;
    for (i = 0; i < MAX_WAIT; i++)
        if (!G.W[i].Kind) {
            WAITER w = {kind, tid, ses, fam, c, txn, NowMs() + ms};
            G.W[i] = w;
            return;
        }
}

/* ================ state of the SIM and the network ================ */
static void Copy(char *d, ULONG size, const UCHAR *s, ULONG n)
{
    n = min(n, size - 1);
    RtlCopyMemory(d, s, n);
    d[n] = 0;
}

static void AskString(CLI *c, USHORT msg, UCHAR id, char *d, ULONG size)
{
    ULONG n;
    const UCHAR *v;
    if (!Ask(c, msg, NULL, 5000) && (v = AnsTlv(id, 1, &n)) != NULL)
        Copy(d, size, v, n);
}

static ULONG ReadSimFile(USHORT file, const USHORT *path, ULONG depth, UCHAR *out, ULONG max)
{
    static const UCHAR session[2] = {0, 0}; /* primary application */
    TLVS t = {0};
    UCHAR f[8];
    ULONG n;
    const UCHAR *v;
    static const UCHAR all[4] = {0};
    Add(&t, 1, session, 2);
    RtlCopyMemory(f, &file, 2);
    f[2] = (UCHAR)(2 * depth);
    RtlCopyMemory(f + 3, path, 2 * depth);
    Add(&t, 2, f, 3 + 2 * depth);
    Add(&t, 3, all, 4);
    if (Ask(&G.Uim, 0x20, &t, 5000) || !(v = AnsTlv(0x11, 2, &n)))
        return 0;
    n = min(min((ULONG)R16(v), n - 2), max);
    RtlCopyMemory(out, v + 2, n);
    return n;
}

static void Digits(const UCHAR *p, ULONG n, ULONG skip, char *d, ULONG size)
{
    ULONG i, o = 0;
    for (i = skip; i < 2 * n && o + 1 < size; i++) {
        UCHAR v = i & 1 ? p[i / 2] >> 4 : p[i / 2] & 15;
        if (v > 9)
            break;
        d[o++] = '0' + v;
    }
    d[o] = 0;
}

static void ReadIdentity(void)
{
    static const USHORT adf[2] = {0x3F00, 0x7FFF};
    UCHAR b[32];
    ULONG n;
    n = ReadSimFile(0x2FE2, adf, 1, b, sizeof b);
    if (n)
        Digits(b, n, 0, G.Iccid, sizeof G.Iccid);
    n = ReadSimFile(0x6FAD, adf, 2, b, sizeof b);
    G.MncLen = n >= 4 && (b[3] & 15) == 3 ? 3 : 2;
    n = ReadSimFile(0x6F07, adf, 2, b, sizeof b);
    if (n >= 2)
        Digits(b + 1, min(n - 1, b[0]), 1, G.Imsi, sizeof G.Imsi);
}

static MSG ReadyInfo(ULONG head)
{
    MSG m = Info(head, 28);
    Set(&m, 0, G.Ready);
    if (G.Ready == 1) {
        Text(&m, 0, 4, G.Imsi);
        Text(&m, 0, 12, G.Iccid);
    }
    return m;
}

static void Activate(ULONG slot, const UCHAR *aid, ULONG n)
{
    static const UCHAR primary[2] = {0, 1};
    TLVS t = {0};
    UCHAR a[34];
    n = min(n, 32);
    a[0] = (UCHAR)slot;
    a[1] = (UCHAR)n;
    RtlCopyMemory(a + 2, aid, n);
    Add(&t, 1, primary, 2);
    Add(&t, 0x10, a, 2 + n);
    Log("start the SIM application in slot %u: %x", slot, Ask(&G.Uim, 0x38, &t, 15000));
}

static void UpdateSim(void)
{
    ULONG n, o, c, cards, ready = 2, slot = 0, idn = 0;
    const UCHAR *v;
    UCHAR app = 0, aid[32];
    G.AskSim = FALSE;
    if (Ask(&G.Uim, 0x2F, NULL, 5000) || !(v = AnsTlv(0x10, 9, &n)))
        return;
    cards = v[8];
    for (c = 0, o = 9; c < cards && o + 6 <= n; c++) {
        ULONG k, apps = v[o + 5];
        UCHAR card = v[o];
        o += 6;
        if (card == 1 && ready == 2)
            ready = 0;
        for (k = 0; k < apps && o + 7 <= n; k++) {
            ULONG len = v[o + 6];
            const UCHAR *e = v + o + 7 + len;
            if (o + 14 + len > n)
                return;
            if (!slot && card == 1 && (v[o] == 1 || v[o] == 2)) { /* SIM or USIM */
                slot = c + 1;
                app = v[o + 1];
                G.Pin = e[1];
                G.PinTries = e[2];
                G.PukTries = e[3];
                idn = min(len, sizeof aid);
                RtlCopyMemory(aid, v + o + 7, idn);
            }
            o += 14 + len;
        }
    }
    if (app != G.App)
        Log("SIM application state %u", app);
    G.App = app;
    if (app == 1 && NowMs() >= G.NextSim) {
        G.NextSim = NowMs() + 10000;
        Activate(slot, aid, idn);
        G.AskSim = TRUE;
        return;
    }
    if (app == 2 || app == 3 || app == 5)
        ready = 6;
    else if (app == 7) {
        if (!G.Imsi[0])
            ReadIdentity();
        ready = G.Imsi[0] ? 1 : 0;
    }
    if (ready != 1) {
        G.Imsi[0] = G.Iccid[0] = 0;
        G.WmsUp = FALSE;
    }
    if (ready != G.Ready) {
        MSG m;
        Log("SIM ready state %u", ready);
        G.Ready = ready;
        G.NextWms = 0;
        m = ReadyInfo(IND_HEAD);
        Indicate(SvcBasic, CID_READY, &m);
    }
}

static void Plmn(char *d, ULONG size, USHORT mcc, USHORT mnc)
{
    BOOLEAN three = mnc > 99 || (mcc >= 310 && mcc <= 316) ||
                    (G.MncLen == 3 && G.Imsi[0] && (ULONG)((G.Imsi[0] - '0') * 100 + (G.Imsi[1] - '0') * 10 +
                                                          (G.Imsi[2] - '0')) == mcc);
    RtlStringCbPrintfA(d, size, three ? "%03u%03u" : "%03u%02u", mcc, mnc);
}

static MSG RegisterInfo(ULONG head)
{
    char id[8];
    MSG m = Info(head, 52);
    Set(&m, 4, G.RegState);
    Set(&m, 8, G.RegMode);
    Set(&m, 12, G.Class);
    Set(&m, 16, 1);
    if (G.Mcc && (G.RegState == 3 || G.RegState == 4)) {
        Plmn(id, sizeof id, G.Mcc, G.Mnc);
        Text(&m, 0, 20, id);
        Text(&m, 0, 28, G.Net);
    }
    Set(&m, 44, 2);    /* the modem attaches by itself */
    Set(&m, 48, 0xFF); /* preferred classes */
    return m;
}

static MSG PacketInfo(ULONG head)
{
    ULONG up = 0, down = 0;
    MSG m = Info(head, 32); /* the last field, frequency range, is for 5G only */
    Set(&m, 4, G.Attached ? 2 : 4);
    /* MBIMEx 2.0: the class in use is one value; with LTE and 5G both set Windows shows LTE */
    Set(&m, 8, G.Class & CLASS_5G_NSA ? CLASS_5G_NSA : G.Class);
    if (G.Attached) {
        up = G.Class & 0xE0 ? 150000000 : G.Class & 0x18 ? 5760000 : 384000;
        down = G.Class & 0xE0 ? 1200000000 : G.Class & 0x18 ? 42000000 : 384000;
    }
    Set(&m, 12, up);
    Set(&m, 20, down);
    Set(&m, 28, G.Class & (CLASS_5G_NSA | CLASS_5G_SA) ? 1 : 0); /* frequency range 1 (below 6 GHz) */
    return m;
}

static MSG SignalInfo(ULONG head)
{
    MSG m = Info(head, 28);
    Set(&m, 0, G.Rssi);
    Set(&m, 4, 99);
    Set(&m, 8, 30);
    if (G.Rsrp) { /* one entry: RSRP, SNR, two thresholds, system */
        ULONG e[6] = {1, G.Rsrp, G.Snr, 0, 0, 0x20};
        Set(&m, 20, Tail(&m, e, sizeof e));
        Set(&m, 24, sizeof e);
    }
    return m;
}

static ULONG ClassOf(UCHAR radio)
{
    return radio == 4 ? 0x03 : radio == 5 ? 0x1C : radio == 8 ? 0x20 : radio == 12 ? CLASS_5G_SA : 0;
}

static void UpdateReg(void)
{
    static const UCHAR states[5] = {1, 3, 2, 6, 0};
    const UCHAR *v;
    ULONG n, i, st = 1, at = 0, cl = 0;
    USHORT mcc = 0, mnc = 0;
    char net[sizeof G.Net] = "";
    G.AskReg = FALSE;
    if (Ask(&G.Nas, 0x24, NULL, 5000))
        return;
    v = AnsTlv(1, 5, &n);
    if (v) {
        st = v[0] < 5 ? states[v[0]] : 0;
        at = v[2] == 1;
        for (i = 0; i < v[4] && 5 + i < n; i++)
            cl |= ClassOf(v[5 + i]);
    }
    v = AnsTlv(0x10, 1, NULL);
    if (v && v[0] == 0 && st == 3)
        st = 4;
    v = AnsTlv(0x12, 5, &n);
    if (v) {
        mcc = R16(v);
        mnc = R16(v + 2);
        Copy(net, sizeof net, v + 5, min(v[4], n - 5));
        for (i = 0; net[i]; i++)
            if (net[i] < 0x20 || net[i] > 0x7E)
                net[i] = 0; /* other alphabets: Windows shows its own name for the number */
    }
    if (st != 3 && st != 4)
        at = 0;
    /* LTE with a 5G link, or a cell that offers to add one and does not forbid it: phones show both as 5G. The link itself is
     * only added while data flows. */
    if (cl & 0x20 && !Ask(&G.Nas, 0x4D, NULL, 5000)) {
        BOOLEAN offered = (v = AnsTlv(0x4E, 1, NULL)) != NULL && v[0] == 1;
        if (offered && (v = AnsTlv(0x4F, 1, NULL)) != NULL && v[0] == 1)
            offered = FALSE;
        if (offered || cl & CLASS_5G_SA)
            cl = (cl & ~CLASS_5G_SA) | CLASS_5G_NSA;
    }
    if (st != G.RegState || cl != G.Class || mcc != G.Mcc || mnc != G.Mnc) {
        MSG m;
        Log("network state %u, class %x, attached %u", st, cl, at);
        G.RegState = st;
        G.Mcc = mcc;
        G.Mnc = mnc;
        RtlCopyMemory(G.Net, net, sizeof net);
        i = G.Class;
        G.Class = cl;
        m = RegisterInfo(IND_HEAD);
        Indicate(SvcBasic, CID_REGISTER, &m);
        if (i != cl)
            G.Attached = ~0u; /* report the class below too */
    }
    if (at != G.Attached) {
        MSG m;
        G.Attached = at;
        m = PacketInfo(IND_HEAD);
        Indicate(SvcBasic, CID_PACKET, &m);
    }
    G.AskSignal = TRUE;
}

static void UpdateSignal(void)
{
    const UCHAR *v;
    LONG level = -200; /* 0 .. 31 */
    ULONG r;
    G.AskSignal = FALSE;
    G.NextSignal = NowMs() + 30000;
    G.AskReg = TRUE;
    if (Ask(&G.Nas, 0x4F, NULL, 5000))
        return;
    G.Rsrp = 0;
    if ((v = AnsTlv(0x14, 6, NULL)) != NULL) { /* LTE: RSRP in dBm, SNR in 0.1 dB */
        LONG p = (SHORT)R16(v + 2), q = (SHORT)R16(v + 4);
        level = max((p + 120) * 31 / 40, 0); /* -120 .. -80 dBm */
        G.Rsrp = max(min(p + 156, 126), 1);
        G.Snr = max(min((q + 230) / 5, 127), 0);
    }
    else if ((v = AnsTlv(0x13, 1, NULL)) != NULL || (v = AnsTlv(0x12, 1, NULL)) != NULL)
        level = ((CHAR)v[0] + 113) / 2;
    r = level == -200 ? 99 : level < 0 ? 0 : level > 31 ? 31 : level;
    if (r != G.Rssi) {
        MSG m;
        Log("signal %u of 31", r);
        G.Rssi = r;
        m = SignalInfo(IND_HEAD);
        Indicate(SvcBasic, CID_SIGNAL, &m);
    }
}

/* ================ SMS ================ */
/* MBIM number of a stored message = number in the store + 1, plus 1024 for the modem's own store (1); 0 = SIM card */
#define SMS_ID(store, i) (((ULONG)(store) << 10) + (i) + 1)
#define SMS_MAX          2047

static void StartWms(void)
{
    /* store and report every class; class 2 belongs on the SIM card, the others in the modem */
    static const UCHAR routes[] = {5, 0, 0, 0, 1, 1, 0, 1, 1, 1, 0, 2, 0, 1, 0, 3, 1, 1, 0, 4, 1, 1};
    TLVS t = {0};
    ULONG n;
    const UCHAR *v;
    G.NextWms = NowMs() + 5000;
    if (!Open(&G.Wms, Q_WMS))
        return;
    Add8(&t, 0x10, 1);
    if (Ask(&G.Wms, 1, &t, 5000))
        return;
    t.N = 0;
    Add(&t, 1, routes, sizeof routes);
    Ask(&G.Wms, 0x32, &t, 5000);
    n = Ask(&G.Wms, 0x34, NULL, 5000);
    if (n == 0x34) /* the store on the SIM card is not ready yet */
        return;
    if (!n && (v = AnsTlv(1, 4, &n)) != NULL)
        Copy(G.Smsc, sizeof G.Smsc, v + 4, min(v[3], n - 4));
    G.WmsUp = TRUE;
    Log("SMS ready");
}

static MSG SmsConfigInfo(ULONG head)
{
    MSG m = Info(head, 24);
    Set(&m, 0, G.WmsUp);
    Set(&m, 8, SMS_MAX);
    if (G.WmsUp)
        Text(&m, 0, 16, G.Smsc);
    return m;
}

typedef struct {
    ULONG Id, Size;
    UCHAR Tag, B[256];
} SMSMSG;

static BOOLEAN ReadSms(ULONG id, SMSMSG *s)
{
    TLVS t = {0};
    UCHAR a[5];
    ULONG n;
    const UCHAR *v;
    a[0] = (UCHAR)((id - 1) >> 10);
    W32(a + 1, (id - 1) & 1023);
    Add(&t, 1, a, 5);
    Add8(&t, 0x10, 1);
    if (Ask(&G.Wms, 0x22, &t, 5000) || !(v = AnsTlv(1, 4, &n)))
        return FALSE;
    s->Id = id;
    s->Tag = v[0];
    s->Size = min(min((ULONG)R16(v + 2), n - 4), sizeof s->B);
    RtlCopyMemory(s->B, v + 4, s->Size);
    return TRUE;
}

/* list of the stored messages with this tag (0 read, 1 unread, 2 sent, 3 not sent) */
static ULONG ListSms(UCHAR store, UCHAR tag, ULONG *ids, ULONG max)
{
    TLVS t = {0};
    ULONG n, i, k;
    const UCHAR *v;
    Add8(&t, 1, store);
    Add8(&t, 0x10, tag);
    Add8(&t, 0x11, 1);
    if (Ask(&G.Wms, 0x31, &t, 5000) || !(v = AnsTlv(1, 4, &n)))
        return 0;
    k = min(min(R32(v), (n - 4) / 5), max);
    for (i = 0; i < k; i++)
        ids[i] = SMS_ID(store, R32(v + 4 + 5 * i) & 1023);
    return k;
}

/* messages that came before Windows listened: announce each one like a new one */
static void TellUnread(void)
{
    ULONG ids[16], n, i;
    UCHAR store;
    for (store = 0; store < 2; store++) {
        n = ListSms(store, 1, ids, ARRAYSIZE(ids));
        for (i = 0; i < n; i++) {
            MSG m = Info(IND_HEAD, 8);
            Set(&m, 0, 2);
            Set(&m, 4, ids[i]);
            Indicate(SvcSms, SMS_STORE, &m);
        }
    }
}

static void SmsReadCmd(ULONG tid, const UCHAR *p, ULONG n)
{
    static const UCHAR status[4] = {1, 0, 3, 2};
    static ULONG ids[64];
    static SMSMSG s;
    ULONG flag, count = 0, got = 0, i, tag, store, table;
    MSG m;
    if (n < 12) {
        Done(SvcSms, SMS_READ, tid, S_PARAMETER, NULL);
        return;
    }
    flag = R32(p + 4);
    if (flag == 1)
        ids[count++] = R32(p + 8);
    else
        for (store = 0; store < 2; store++)
            for (tag = 0; tag < 4; tag++)
                if (!flag || status[tag] == (flag == 2 ? 0 : flag == 3 ? 1 : flag == 4 ? 3 : 2))
                    count += ListSms((UCHAR)store, (UCHAR)tag, ids + count, 64 - count);
    m = Info(CMD_HEAD, 8 + 8 * count);
    for (i = 0; i < count; i++) {
        ULONG at;
        if (!ids[i] || ids[i] > SMS_MAX || !ReadSms(ids[i], &s))
            continue;
        at = Tail(&m, NULL, 16 + s.Size);
        if (!at)
            break;
        Set(&m, at, s.Id);
        Set(&m, at + 4, status[s.Tag & 3]);
        Set(&m, at + 8, 16);
        Set(&m, at + 12, s.Size);
        RtlCopyMemory(InfoPtr(&m, at + 16), s.B, s.Size);
        table = 8 + 8 * got++;
        Set(&m, table, at);
        Set(&m, table + 4, 16 + s.Size);
    }
    Set(&m, 4, got);
    if (flag == 1 && !got)
        Done(SvcSms, SMS_READ, tid, S_SMS_INDEX, NULL);
    else
        Done(SvcSms, SMS_READ, tid, S_OK, &m);
}

static void SmsSendCmd(ULONG tid, const UCHAR *p, ULONG n)
{
    TLVS t = {0};
    UCHAR b[260];
    ULONG o, k;
    USHORT txn;
    if (n < 12 || R32(p) != 0) {
        Done(SvcSms, SMS_SEND, tid, S_PARAMETER, NULL);
        return;
    }
    o = R32(p + 4);
    k = R32(p + 8);
    if (o == 8) /* counted from the inner structure */
        o += 4;
    if (!k || k > 255 || o < 12 || o > n || k > n - o) {
        Done(SvcSms, SMS_SEND, tid, S_PARAMETER, NULL);
        return;
    }
    b[0] = 6; /* 3GPP message */
    b[1] = (UCHAR)k;
    b[2] = 0;
    RtlCopyMemory(b + 3, p + o, k);
    Add(&t, 1, b, 3 + k);
    txn = Send(&G.Wms, 0x20, &t);
    if (txn)
        Remember(WAIT_SEND, &G.Wms, txn, tid, 0, 0, 60000);
    else
        Done(SvcSms, SMS_SEND, tid, S_FAILURE, NULL);
}

static void SmsDeleteCmd(ULONG tid, const UCHAR *p, ULONG n)
{
    ULONG flag, id, r = 0, i;
    if (n < 8) {
        Done(SvcSms, SMS_DELETE, tid, S_PARAMETER, NULL);
        return;
    }
    flag = R32(p);
    id = R32(p + 4);
    for (i = 0; i < 2; i++) {
        TLVS t = {0};
        if (flag == 1 && (!id || id > SMS_MAX)) {
            r = 1;
            break;
        }
        Add8(&t, 1, (UCHAR)(flag == 1 ? (id - 1) >> 10 : i));
        if (flag == 1)
            Add32(&t, 0x10, (id - 1) & 1023);
        else if (flag >= 2 && flag <= 5)
            Add8(&t, 0x11, (UCHAR)(flag == 2 ? 1 : flag == 3 ? 0 : flag == 4 ? 2 : 3));
        Add8(&t, 0x12, 1);
        r = Ask(&G.Wms, 0x24, &t, 5000);
        if (flag == 1)
            break;
        r = 0; /* an empty store is no error */
    }
    Done(SvcSms, SMS_DELETE, tid, r ? S_SMS_INDEX : S_OK, NULL);
}

static void SmsCommand(ULONG tid, ULONG cid, ULONG set, const UCHAR *p, ULONG n)
{
    MSG m;
    if (cid != SMS_CONFIG && !G.WmsUp) {
        Done(SvcSms, cid, tid, G.Ready == 2 ? S_NO_SIM : S_NOT_READY, NULL);
        return;
    }
    switch (cid) {
    case SMS_CONFIG: /* the service centre comes from the SIM and stays as it is */
        m = SmsConfigInfo(CMD_HEAD);
        Done(SvcSms, cid, tid, S_OK, &m);
        break;
    case SMS_READ: SmsReadCmd(tid, p, n); break;
    case SMS_SEND: SmsSendCmd(tid, p, n); break;
    case SMS_DELETE: SmsDeleteCmd(tid, p, n); break;
    case SMS_STORE:
        m = Info(CMD_HEAD, 8);
        Done(SvcSms, cid, tid, S_OK, &m);
        break;
    default: Done(SvcSms, cid, tid, S_UNSUPPORTED, NULL);
    }
}

/* ================ data sessions ================ */
static const ULONG Endpoint[2] = {3, 4}; /* PCIe, interface 4: the modem's data port to the main system */

/* must match the answer to the adapter's question in FormatCmd */
#define DL_COUNT 20
#define DL_SIZE  0x7800
#define UL_COUNT 10
#define UL_SIZE  0x3C00

static BOOLEAN SetFormat(void)
{
    CLI c = {0};
    TLVS t = {0};
    ULONG r = 0xFFFF;
    const UCHAR *v;
    if (!Open(&c, Q_WDA))
        return FALSE;
    Add8(&t, 0x10, 0);
    Add32(&t, 0x11, 2); /* raw IP */
    Add32(&t, 0x12, 5); /* QMAP, both directions */
    Add32(&t, 0x13, 5);
    Add32(&t, 0x15, DL_COUNT);
    Add32(&t, 0x16, DL_SIZE);
    Add(&t, 0x17, Endpoint, 8);
    Add32(&t, 0x1B, UL_COUNT);
    Add32(&t, 0x1C, UL_SIZE);
    r = Ask(&c, 0x20, &t, 5000);
    if (!r)
        Log("data format: up %x down %x, down max %u x %x", (v = AnsTlv(0x12, 4, NULL)) ? R32(v) : 0,
            (v = AnsTlv(0x13, 4, NULL)) ? R32(v) : 0, (v = AnsTlv(0x15, 4, NULL)) ? R32(v) : 0,
            (v = AnsTlv(0x16, 4, NULL)) ? R32(v) : 0);
    Close(&c);
    return !r;
}

static void FormatCmd(ULONG tid, ULONG cid)
{
    static const ULONG f[8] = {1, 1, DL_COUNT, DL_SIZE, 1, UL_COUNT, UL_SIZE, 0}; /* 1 = QMAP without checksum fields */
    MSG m = Info(CMD_HEAD, sizeof f);
    if (cid != 1) {
        Done(SvcFormat, cid, tid, S_UNSUPPORTED, NULL);
        return;
    }
    RtlCopyMemory(InfoPtr(&m, 0), f, sizeof f);
    Done(SvcFormat, cid, tid, S_OK, &m);
}

static MSG ConnectInfo(ULONG head, ULONG k)
{
    SES *s = &G.S[k];
    MSG m = Info(head, 36);
    Set(&m, 0, k);
    Set(&m, 4, s->Busy ? 2 : s->Got ? 1 : 3);
    Set(&m, 12, s->Got);
    RtlCopyMemory(InfoPtr(&m, 16), CtxInternet, 16);
    Set(&m, 32, s->Error);
    return m;
}

static BOOLEAN PrepareSes(ULONG k, ULONG fam)
{
    CLI *c = &G.S[k].C[fam];
    TLVS t = {0};
    Close(c);
    if (!Open(c, Q_WDS))
        return FALSE;
    Add(&t, 0x10, Endpoint, 8);
    Add8(&t, 0x11, (UCHAR)k); /* the adapter uses the session number as the multiplex number */
    Add32(&t, 0x13, 1);
    if (Ask(c, 0xA2, &t, 5000))
        return FALSE;
    t.N = 0;
    Add8(&t, 1, fam ? 6 : 4);
    return !Ask(c, 0x4D, &t, 5000);
}

/* starts the next address family, or finishes the request */
static void Dial(ULONG k)
{
    SES *s = &G.S[k];
    MSG m;
    ULONG fam;
    for (fam = 0; fam < 2; fam++) {
        TLVS t;
        USHORT txn;
        if (!(s->Want & ~s->Tried & (1 << fam)))
            continue;
        s->Tried |= 1 << fam;
        if (!PrepareSes(k, fam))
            continue;
        t = s->Dial;
        Add8(&t, 0x19, fam ? 6 : 4);
        txn = Send(&s->C[fam], 0x20, &t);
        if (!txn)
            continue;
        Remember(WAIT_CONNECT, &s->C[fam], txn, 0, k, fam, 60000);
        return;
    }
    s->Busy = FALSE;
    RtlZeroMemory(&s->Dial, sizeof s->Dial);
    Log("session %u: families %u, network code %u", k, s->Got, s->Error);
    m = ConnectInfo(CMD_HEAD, k);
    Done(SvcBasic, CID_CONNECT, s->Tid, s->Got ? S_OK : S_FAILURE, &m);
}

static void Hangup(ULONG k)
{
    SES *s = &G.S[k];
    ULONG fam;
    for (fam = 0; fam < 2; fam++) {
        if (s->Got & (1 << fam)) {
            TLVS t = {0};
            Add32(&t, 1, s->Handle[fam]);
            Ask(&s->C[fam], 0x21, &t, 10000);
        }
        Close(&s->C[fam]);
    }
    s->Got = 0;
    s->Busy = FALSE;
}

/* text field of a command as single bytes; FALSE = bad field or other alphabet */
static BOOLEAN GetText(const UCHAR *p, ULONG n, ULONG field, char *d, ULONG size, ULONG *len)
{
    ULONG o = R32(p + field), k = R32(p + field + 4), i;
    *len = 0;
    d[0] = 0;
    if (!k)
        return TRUE;
    if (o > n || k > n - o || k / 2 >= size)
        return FALSE;
    for (i = 0; i < k / 2; i++) {
        USHORT w = R16(p + o + 2 * i);
        if (w > 0x7E)
            return FALSE;
        d[i] = (char)w;
    }
    d[i] = 0;
    *len = (ULONG)strlen(d);
    return TRUE;
}

static void ConnectCmd(ULONG tid, ULONG set, const UCHAR *p, ULONG n)
{
    char txt[128];
    ULONG k, len, type, auth;
    SES *s;
    MSG m;
    if (n < (set ? 60u : 4u) || (k = R32(p)) >= MAX_SES) {
        Done(SvcBasic, CID_CONNECT, tid, n < 4 ? S_PARAMETER : S_MAX_CONTEXT, NULL);
        return;
    }
    s = &G.S[k];
    if (!set || (R32(p + 4) == 1 && s->Got)) {
        m = ConnectInfo(CMD_HEAD, k);
        Done(SvcBasic, CID_CONNECT, tid, S_OK, &m);
        return;
    }
    if (R32(p + 4) != 1) {
        ULONG was = s->Got | s->Busy;
        if (s->Busy) {
            m = ConnectInfo(CMD_HEAD, k);
            Done(SvcBasic, CID_CONNECT, s->Tid, S_FAILURE, &m);
        }
        Hangup(k);
        s->Error = 0;
        m = ConnectInfo(CMD_HEAD, k);
        Done(SvcBasic, CID_CONNECT, tid, was ? S_OK : S_NO_CONTEXT, &m);
        return;
    }
    if (s->Busy || !G.Attached) {
        Done(SvcBasic, CID_CONNECT, tid, s->Busy ? S_BUSY : S_NO_NETWORK, NULL);
        return;
    }
    RtlZeroMemory(&s->Dial, sizeof s->Dial);
    if (!GetText(p, n, 8, txt, sizeof txt, &len))
        goto bad;
    if (len)
        Add(&s->Dial, 0x14, txt, len);
    if (!GetText(p, n, 16, txt, sizeof txt, &len))
        goto bad;
    if (len)
        Add(&s->Dial, 0x17, txt, len);
    if (!GetText(p, n, 24, txt, sizeof txt, &len))
        goto bad;
    if (len)
        Add(&s->Dial, 0x18, txt, len);
    auth = R32(p + 36);
    if (auth)
        Add8(&s->Dial, 0x16, auth == 1 ? 1 : 2);
    type = R32(p + 40);
    s->Want = type == 1 ? 1 : type == 2 ? 2 : 3;
    s->Tried = s->Got = 0;
    s->Error = 0;
    s->Busy = TRUE;
    s->Tid = tid;
    Dial(k);
    return;
bad:
    RtlZeroMemory(&s->Dial, sizeof s->Dial);
    Done(SvcBasic, CID_CONNECT, tid, S_PARAMETER, NULL);
}

static void IpCmd(ULONG tid, const UCHAR *p, ULONG n)
{
    ULONG k, i, d;
    UCHAR b[40];
    const UCHAR *v;
    SES *s;
    MSG m;
    static const UCHAR dns4[2] = {0x15, 0x16}, dns6[2] = {0x27, 0x28};
    if (n < 4 || (k = R32(p)) >= MAX_SES || !G.S[k].Got) {
        Done(SvcBasic, CID_IP, tid, n < 4 ? S_PARAMETER : S_NO_CONTEXT, NULL);
        return;
    }
    s = &G.S[k];
    m = Info(CMD_HEAD, 60);
    Set(&m, 0, k);
#define REV(at, src) (b[at] = (src)[3], b[(at) + 1] = (src)[2], b[(at) + 2] = (src)[1], b[(at) + 3] = (src)[0])
    for (i = 0; i < 2; i++) {
        TLVS t = {0};
        ULONG have = 0;
        if (!(s->Got & (1 << i)))
            continue;
        Add32(&t, 0x10, 0xFFFFFFFF);
        if (Ask(&s->C[i], 0x2D, &t, 5000))
            continue;
        if (!i && (v = AnsTlv(0x1E, 4, NULL)) != NULL) {
            const UCHAR *mask = AnsTlv(0x21, 4, NULL);
            ULONG bits = 32;
            if (mask)
                for (bits = 0; bits < 32 && (R32(mask) << bits & 0x80000000); bits++)
                    ;
            W32(b, bits);
            REV(4, v);
            Set(&m, 12, 1);
            Set(&m, 16, Tail(&m, b, 8));
            have |= 1;
            if ((v = AnsTlv(0x20, 4, NULL)) != NULL) {
                REV(0, v);
                Set(&m, 28, Tail(&m, b, 4));
                have |= 2;
            }
            for (d = 0, k = 0; k < 2; k++)
                if ((v = AnsTlv(dns4[k], 4, NULL)) != NULL && R32(v)) {
                    REV(4 * d, v);
                    d++;
                }
            if (d) {
                Set(&m, 36, d);
                Set(&m, 40, Tail(&m, b, 4 * d));
                have |= 4;
            }
        }
        if (i && (v = AnsTlv(0x25, 17, NULL)) != NULL) {
            W32(b, v[16]);
            RtlCopyMemory(b + 4, v, 16);
            Set(&m, 20, 1);
            Set(&m, 24, Tail(&m, b, 20));
            have |= 1;
            if ((v = AnsTlv(0x26, 16, NULL)) != NULL) {
                Set(&m, 32, Tail(&m, v, 16));
                have |= 2;
            }
            for (d = 0, k = 0; k < 2; k++)
                if ((v = AnsTlv(dns6[k], 16, NULL)) != NULL)
                    RtlCopyMemory(b + 16 * d++, v, 16);
            if (d) {
                Set(&m, 44, d);
                Set(&m, 48, Tail(&m, b, 16 * d));
                have |= 4;
            }
        }
        if ((v = AnsTlv(0x29, 4, NULL)) != NULL && R32(v)) {
            Set(&m, i ? 56 : 52, R32(v));
            have |= 8;
        }
        Set(&m, i ? 8 : 4, have);
    }
    Done(SvcBasic, CID_IP, tid, S_OK, &m);
}

/* ================ other commands ================ */
static MSG PinInfo(ULONG head)
{
    MSG m = Info(head, 12);
    if (G.App == 2) {
        Set(&m, 0, 2);
        Set(&m, 4, 1);
        Set(&m, 8, G.PinTries);
    } else if (G.App == 3) {
        Set(&m, 0, 11);
        Set(&m, 4, 1);
        Set(&m, 8, G.PukTries);
    } else
        Set(&m, 8, 0xFFFFFFFF);
    return m;
}

static void PinCmd(ULONG tid, ULONG set, const UCHAR *p, ULONG n)
{
    static const UCHAR session[2] = {0, 0};
    char pin[20], pin2[20];
    ULONG a, b, type, op, r = S_PARAMETER, at = 0;
    TLVS t = {0};
    UCHAR v[48];
    USHORT msg;
    MSG m;
    if (set) {
        if (n < 24 || !GetText(p, n, 8, pin, sizeof pin, &a) || !GetText(p, n, 16, pin2, sizeof pin2, &b))
            goto out;
        type = R32(p);
        op = R32(p + 4);
        v[at++] = 1; /* PIN1 */
        if (type == 11 && op == 0 && a && b)
            msg = 0x27;
        else if (type == 2 && op == 0 && a)
            msg = 0x26;
        else if (type == 2 && (op == 1 || op == 2) && a) {
            msg = 0x25;
            v[at++] = op == 1;
        } else if (type == 2 && op == 3 && a && b)
            msg = 0x28;
        else {
            r = S_UNSUPPORTED;
            goto out;
        }
        v[at++] = (UCHAR)a;
        RtlCopyMemory(v + at, pin, a);
        at += a;
        if (msg == 0x27 || msg == 0x28) {
            v[at++] = (UCHAR)b;
            RtlCopyMemory(v + at, pin2, b);
            at += b;
        }
        Add(&t, 1, session, 2);
        Add(&t, 2, v, at);
        r = Ask(&G.Uim, msg, &t, 15000) ? S_FAILURE : S_OK;
        UpdateSim();
    } else
        r = G.Ready == 2 ? S_NO_SIM : S_OK;
out:
    RtlSecureZeroMemory(pin, sizeof pin);
    RtlSecureZeroMemory(pin2, sizeof pin2);
    RtlSecureZeroMemory(v, sizeof v);
    RtlSecureZeroMemory(&t, sizeof t);
    m = PinInfo(CMD_HEAD);
    Done(SvcBasic, CID_PIN, tid, r, &m);
}

static void RadioCmd(ULONG tid, ULONG set, const UCHAR *p, ULONG n)
{
    MSG m;
    const UCHAR *v;
    if (set && n >= 4) {
        TLVS t = {0};
        Add8(&t, 1, R32(p) ? 0 : 1); /* online / low power */
        if (!Ask(&G.Dms, 0x2E, &t, 10000))
            G.Radio = R32(p) != 0;
        G.AskReg = TRUE;
    } else if (!Ask(&G.Dms, 0x2D, NULL, 5000) && (v = AnsTlv(1, 1, NULL)) != NULL)
        G.Radio = v[0] == 0;
    m = Info(CMD_HEAD, 8);
    Set(&m, 0, 1);
    Set(&m, 4, G.Radio);
    Done(SvcBasic, CID_RADIO, tid, S_OK, &m);
}

static void CapsCmd(ULONG tid)
{
    MSG m;
    if (!G.Imei[0])
        AskString(&G.Dms, 0x25, 0x11, G.Imei, sizeof G.Imei);
    if (!G.Rev[0])
        AskString(&G.Dms, 0x23, 1, G.Rev, 31);
    m = Info(CMD_HEAD, 64);
    Set(&m, 0, 1);     /* built in */
    Set(&m, 4, 1);     /* GSM family */
    Set(&m, 8, 1);     /* no voice over this interface */
    Set(&m, 12, 2);    /* removable SIM */
    Set(&m, 16, 0xFF); /* GPRS .. LTE, 5G NSA and SA */
    Set(&m, 20, 3);    /* SMS send and receive */
    Set(&m, 24, 1);    /* manual network choice */
    Set(&m, 28, MAX_SES);
    Text(&m, 0, 40, G.Imei);
    Text(&m, 0, 48, G.Rev);
    Text(&m, 0, 56, "SDX55");
    Done(SvcBasic, CID_CAPS, tid, S_OK, &m);
}

static void HomeCmd(ULONG tid, ULONG set)
{
    char id[8], name[40] = "";
    const UCHAR *v;
    ULONG n;
    MSG m;
    if (set || !G.Imsi[0]) {
        Done(SvcBasic, CID_HOME, tid, set ? S_UNSUPPORTED : G.Ready == 2 ? S_NO_SIM : S_NOT_READY, NULL);
        return;
    }
    Copy(id, sizeof id, (UCHAR *)G.Imsi, 3 + G.MncLen);
    if (!Ask(&G.Nas, 0x25, NULL, 5000) && (v = AnsTlv(1, 5, &n)) != NULL)
        Copy(name, sizeof name, v + 5, min(v[4], n - 5));
    for (n = 0; name[n]; n++)
        if (name[n] < 0x20 || name[n] > 0x7E)
            name[n] = 0;
    m = Info(CMD_HEAD, 32);
    Text(&m, 0, 0, id);
    Set(&m, 8, 1);
    Text(&m, 0, 12, name);
    Set(&m, 20, 1);
    Set(&m, 24, 99);
    Set(&m, 28, 99);
    Done(SvcBasic, CID_HOME, tid, S_OK, &m);
}

static void RegisterCmd(ULONG tid, ULONG set, const UCHAR *p, ULONG n)
{
    MSG m;
    ULONG r = S_OK;
    if (set) {
        char id[8];
        ULONG len;
        TLVS t = {0};
        UCHAR v[5] = {0};
        if (n < 16 || !GetText(p, n, 0, id, sizeof id, &len) || (R32(p + 8) == 1 && len < 5)) {
            Done(SvcBasic, CID_REGISTER, tid, S_PARAMETER, NULL);
            return;
        }
        if (R32(p + 8) == 1) {
            USHORT mcc = (id[0] - '0') * 100 + (id[1] - '0') * 10 + id[2] - '0', mnc = 0;
            for (len = 3; id[len]; len++)
                mnc = mnc * 10 + id[len] - '0';
            v[0] = 1;
            RtlCopyMemory(v + 1, &mcc, 2);
            RtlCopyMemory(v + 3, &mnc, 2);
        }
        Add(&t, 0x16, v, 5);
        r = Ask(&G.Nas, 0x34, &t, 30000) ? S_FAILURE : S_OK;
        if (!r)
            G.RegMode = v[0] ? 2 : 1;
        G.AskReg = TRUE;
    }
    m = RegisterInfo(CMD_HEAD);
    Done(SvcBasic, CID_REGISTER, tid, r, &m);
}

static void ServicesCmd(ULONG tid)
{
    static const ULONG basic[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 15, 16, 19, 20, 21, 22}, sms[] = {1, 2, 3, 4, 5};
    MSG m = Info(CMD_HEAD, 24);
    ULONG i;
    Set(&m, 0, 2);
    for (i = 0; i < 2; i++) {
        ULONG n = i ? ARRAYSIZE(sms) : ARRAYSIZE(basic), at = Tail(&m, NULL, 28 + 4 * n);
        RtlCopyMemory(InfoPtr(&m, at), i ? SvcSms : SvcBasic, 16);
        Set(&m, at + 24, n);
        RtlCopyMemory(InfoPtr(&m, at + 28), i ? sms : basic, 4 * n);
        Set(&m, 8 + 8 * i, at);
        Set(&m, 12 + 8 * i, 28 + 4 * n);
    }
    Done(SvcBasic, CID_SERVICES, tid, S_OK, &m);
}

static void BasicCommand(ULONG tid, ULONG cid, ULONG set, const UCHAR *p, ULONG n)
{
    MSG m;
    USHORT txn;
    switch (cid) {
    case CID_CAPS: CapsCmd(tid); break;
    case CID_READY:
        m = ReadyInfo(CMD_HEAD);
        Done(SvcBasic, cid, tid, S_OK, &m);
        break;
    case CID_RADIO: RadioCmd(tid, set, p, n); break;
    case CID_PIN: PinCmd(tid, set, p, n); break;
    case CID_PINLIST:
        m = Info(CMD_HEAD, 160);
        Set(&m, 0, G.Pin == 3 ? 2 : 1); /* PIN1: mode, numeric, 4 .. 8 digits */
        Set(&m, 4, 1);
        Set(&m, 8, 4);
        Set(&m, 12, 8);
        Done(SvcBasic, cid, tid, S_OK, &m);
        break;
    case CID_HOME: HomeCmd(tid, set); break;
    case CID_PREFERRED:
        m = Info(CMD_HEAD, 4);
        Done(SvcBasic, cid, tid, set ? S_UNSUPPORTED : S_OK, set ? NULL : &m);
        break;
    case CID_VISIBLE:
        txn = Send(&G.Nas, 0x21, NULL);
        if (txn)
            Remember(WAIT_SCAN, &G.Nas, txn, tid, 0, 0, 180000);
        else
            Done(SvcBasic, cid, tid, S_FAILURE, NULL);
        break;
    case CID_REGISTER: RegisterCmd(tid, set, p, n); break;
    case CID_PACKET:
        if (set && n >= 4) {
            TLVS t = {0};
            Add8(&t, 0x10, R32(p) ? 2 : 1);
            Ask(&G.Nas, 0x23, &t, 30000);
            UpdateReg();
        }
        m = PacketInfo(CMD_HEAD);
        Done(SvcBasic, cid, tid, S_OK, &m);
        break;
    case CID_SIGNAL:
        m = SignalInfo(CMD_HEAD);
        Done(SvcBasic, cid, tid, S_OK, &m);
        break;
    case CID_CONNECT: ConnectCmd(tid, set, p, n); break;
    case CID_CONTEXTS:
        m = Info(CMD_HEAD, 4);
        Done(SvcBasic, cid, tid, set ? S_UNSUPPORTED : S_OK, set ? NULL : &m);
        break;
    case CID_IP: IpCmd(tid, p, n); break;
    case CID_SERVICES: ServicesCmd(tid); break;
    case CID_SUBSCRIBE: /* every indication is always sent */
        n = min(n, 2048);
        m = Info(CMD_HEAD, n);
        RtlCopyMemory(InfoPtr(&m, 0), p, n);
        Done(SvcBasic, cid, tid, S_OK, &m);
        break;
    case CID_STATS:
        m = Info(CMD_HEAD, 48);
        Done(SvcBasic, cid, tid, S_OK, &m);
        break;
    case CID_IDLE:
    case CID_EMERGENCY:
        m = Info(CMD_HEAD, 4);
        if (cid == CID_IDLE && n >= 4)
            Set(&m, 0, R32(p));
        Done(SvcBasic, cid, tid, S_OK, &m);
        break;
    default: Done(SvcBasic, cid, tid, S_UNSUPPORTED, NULL);
    }
}

/* ================ messages of the modem ================ */
static void ScanDone(ULONG tid, const UCHAR *q, ULONG len)
{
    static UCHAR copy[0x1000];
    ULONG n = 0, i, o = 2, count, got = 0;
    const UCHAR *v = Result(q, len) ? NULL : Tlv(q, len, 0x10, 2, &n);
    MSG m;
    if (!v || n > sizeof copy) {
        Done(SvcBasic, CID_VISIBLE, tid, S_FAILURE, NULL);
        return;
    }
    RtlCopyMemory(copy, v, n);
    count = min(R16(copy), 40);
    m = Info(CMD_HEAD, 4 + 8 * count);
    for (i = 0; i < count && o + 6 <= n; i++) {
        UCHAR st = copy[o + 4], k = copy[o + 5];
        char id[8], name[40];
        ULONG at, bits = 8;
        if (o + 6 + k > n)
            break;
        Plmn(id, sizeof id, R16(copy + o), R16(copy + o + 2));
        Copy(name, sizeof name, copy + o + 6, k);
        if ((st & 3) == 1)
            bits |= 16;
        if ((st >> 2 & 3) == 1)
            bits |= 1;
        if ((st >> 4 & 3) == 1)
            bits |= 2;
        if ((st >> 6 & 3) == 1)
            bits |= 4;
        at = Tail(&m, NULL, 32);
        if (!at)
            break;
        Text(&m, at, 0, id);
        Set(&m, at + 8, bits);
        Text(&m, at, 12, name);
        Set(&m, at + 20, 1);
        Set(&m, at + 24, 99);
        Set(&m, at + 28, 99);
        Set(&m, 4 + 8 * got, at);
        Set(&m, 8 + 8 * got++, m.N - at);
        o += 6 + k;
    }
    Set(&m, 0, got);
    Done(SvcBasic, CID_VISIBLE, tid, S_OK, &m);
}

static void Finish(WAITER *w, const UCHAR *q, ULONG len) /* q = NULL: no answer in time */
{
    WAITER x = *w;
    ULONG r = q ? Result(q, len) : 0xFFFF;
    const UCHAR *v;
    MSG m;
    w->Kind = WAIT_NONE;
    if (x.Kind == WAIT_CONNECT) {
        SES *s = &G.S[x.Ses];
        if (!r && (v = Tlv(q, len, 1, 4, NULL)) != NULL) {
            s->Handle[x.Fam] = R32(v);
            s->Got |= 1 << x.Fam;
        } else {
            if ((v = Tlv(q, len, 0x11, 4, NULL)) != NULL)
                s->Error = R16(v + 2);
            Log("session %u IPv%u: error %x, reason type %u code %u", x.Ses, x.Fam ? 6 : 4, r, v ? R16(v) : 0,
                v ? R16(v + 2) : 0);
        }
        Dial(x.Ses);
    } else if (x.Kind == WAIT_SCAN) {
        if (q)
            ScanDone(x.Tid, q, len);
        else
            Done(SvcBasic, CID_VISIBLE, x.Tid, S_FAILURE, NULL);
    } else if (x.Kind == WAIT_SEND) {
        Log("SMS send: result %x", r);
        v = r ? NULL : Tlv(q, len, 1, 2, NULL);
        m = Info(CMD_HEAD, 4);
        if (v)
            Set(&m, 0, R16(v));
        Done(SvcSms, SMS_SEND, x.Tid, r ? S_FAILURE : S_OK, r ? NULL : &m);
    }
}

static void FromModem(CLI *c, const UCHAR *q, ULONG len)
{
    ULONG i, k;
    USHORT msg = R16(q + 3);
    const UCHAR *v;
    if (q[0] & 2) {
        for (i = 0; i < MAX_WAIT; i++)
            if (G.W[i].Kind && G.W[i].C == c && G.W[i].Txn == R16(q + 1)) {
                Finish(&G.W[i], q, len);
                return;
            }
        return;
    }
    if (!(q[0] & 4))
        return;
    if (c == &G.Uim)
        G.AskSim = TRUE;
    else if (c == &G.Nas) {
        if (msg == 0x51)
            G.AskSignal = TRUE;
        else
            G.AskReg = TRUE;
    } else if (c == &G.Wms && msg == 1 && (v = Tlv(q, len, 0x10, 5, NULL)) != NULL) {
        MSG m = Info(IND_HEAD, 8);
        Set(&m, 0, 2);
        Set(&m, 4, SMS_ID(v[0], R32(v + 1) & 1023));
        Indicate(SvcSms, SMS_STORE, &m);
    } else if (msg == 0x22 && (v = Tlv(q, len, 1, 1, NULL)) != NULL && v[0] == 1) {
        for (k = 0; k < MAX_SES; k++)
            for (i = 0; i < 2; i++)
                if (c == &G.S[k].C[i] && (G.S[k].Got & (1 << i))) {
                    G.S[k].Got &= ~(1 << i);
                    Log("session %u IPv%u was closed by the network", k, i ? 6 : 4);
                    if (!G.S[k].Got && !G.S[k].Busy) {
                        MSG m = ConnectInfo(IND_HEAD, k);
                        Indicate(SvcBasic, CID_CONNECT, &m);
                    }
                }
    }
}

static void Pump(void)
{
    CLI *all[4 + 2 * MAX_SES] = {&G.Dms, &G.Nas, &G.Uim, &G.Wms};
    static UCHAR copy[sizeof G.Rd];
    ULONG i, n;
    LONGLONG now = NowMs();
    for (i = 0; i < 2 * MAX_SES; i++)
        all[4 + i] = &G.S[i / 2].C[i & 1];
    for (;;) {
        if (!IsListEmpty(&G.Later)) {
            PKT *k = CONTAINING_RECORD(RemoveHeadList(&G.Later), PKT, Link);
            CLI *c;
            RtlCopyMemory(&c, k->B, sizeof c);
            FromModem(c, k->B + sizeof c, k->Len);
            ExFreePoolWithTag(k, TAG);
            continue;
        }
        for (i = 0; i < ARRAYSIZE(all); i++)
            if ((n = ReadOne(all[i])) != 0) {
                RtlCopyMemory(copy, G.Rd, n);
                FromModem(all[i], copy, n);
                break;
            }
        if (i == ARRAYSIZE(all))
            break;
    }
    for (i = 0; i < MAX_WAIT; i++)
        if (G.W[i].Kind && now > G.W[i].Until)
            Finish(&G.W[i], NULL, 0);
}

static void ModemDown(void)
{
    ULONG k, i;
    for (k = 0; k < MAX_SES; k++) {
        BOOLEAN was = G.S[k].Got || G.S[k].Busy;
        for (i = 0; i < 2; i++)
            Close(&G.S[k].C[i]);
        G.S[k].Got = 0;
        G.S[k].Busy = FALSE;
        if (was) {
            MSG m = ConnectInfo(IND_HEAD, k);
            Indicate(SvcBasic, CID_CONNECT, &m);
        }
    }
    Close(&G.Dms);
    Close(&G.Nas);
    Close(&G.Uim);
    Close(&G.Wms);
    FreeList(&G.Later);
    G.Up = G.WmsUp = G.Lost = FALSE;
    G.App = 0;
}

/* connects to the modem's services once they are there */
static void ModemUp(void)
{
    TLVS t = {0};
    G.NextTry = NowMs() + 1000;
    if (!Open(&G.Dms, Q_DMS) || !Open(&G.Nas, Q_NAS) || !Open(&G.Uim, Q_UIM))
        return;
    AskString(&G.Dms, 0x25, 0x11, G.Imei, sizeof G.Imei);
    if (!G.Imei[0] || !SetFormat())
        return;
    AskString(&G.Dms, 0x23, 1, G.Rev, 31);
    Add32(&t, 1, 1); /* tell card changes */
    Ask(&G.Uim, 0x2E, &t, 5000);
    t.N = 0;
    Add8(&t, 0x13, 1); /* tell network changes */
    Add8(&t, 0x19, 1); /* and signal changes */
    Ask(&G.Nas, 3, &t, 5000);
    G.Up = G.AskSim = G.AskReg = TRUE;
    Log("modem services connected");
}

static void FromHost(const UCHAR *p, ULONG n)
{
    ULONG type, tid, cid, set, len;
    const UCHAR *svc;
    if (n < 12 || R32(p + 4) > n)
        return;
    type = R32(p);
    tid = R32(p + 8);
    if (type == M_OPEN) {
        Log("open");
        G.OpenWait = TRUE; /* answered when the modem is ready, see Worker */
        G.OpenTid = tid;
        G.OpenSince = NowMs();
    } else if (type == M_CLOSE) {
        ULONG k;
        Log("close");
        for (k = 0; k < MAX_SES; k++)
            if (G.S[k].Got || G.S[k].Busy)
                Hangup(k);
        G.Opened = G.OpenWait = FALSE;
        Simple(M_CLOSE | M_DONE, tid, S_OK);
    } else if (type == M_COMMAND && n >= CMD_HEAD) {
        cid = R32(p + 0x24);
        set = R32(p + 0x28);
        len = R32(p + 0x2C);
        svc = p + 20;
        if (R32(p + 12) != 1 || len > n - CMD_HEAD) {
            Simple(M_ERROR, tid, 1); /* no command needs more than one part */
            return;
        }
        p += CMD_HEAD;
        if (!memcmp(svc, SvcBasic, 16)) {
            Log("<- basic %u %s size %u", cid, set ? "set" : "query", len);
            BasicCommand(tid, cid, set, p, len);
        } else if (!memcmp(svc, SvcSms, 16)) {
            Log("<- SMS %u %s size %u", cid, set ? "set" : "query", len);
            SmsCommand(tid, cid, set, p, len);
        } else if (!memcmp(svc, SvcFormat, 16)) {
            Log("<- data format %u", cid);
            FormatCmd(tid, cid);
        } else {
            Log("<- unknown service %02x%02x%02x%02x command %u", svc[0], svc[1], svc[2], svc[3], cid);
            Done(svc, cid, tid, S_UNSUPPORTED, NULL);
        }
    }
}

static void Worker(void *arg)
{
    void *w[4] = {&G.EvStop, &G.EvHost, G.EvQmi, &G.EvRx};
    KWAIT_BLOCK wb[4];
    UNICODE_STRING nm = RTL_CONSTANT_STRING(L"\\SystemRoot\\Temp\\qcmbbqmi.log");
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io;
    InitializeObjectAttributes(&oa, &nm, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateFile(&G.Log, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &io, NULL, FILE_ATTRIBUTE_NORMAL,
                                 FILE_SHARE_READ, FILE_OPEN_IF,
                                 FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0)))
        G.Log = NULL;
    Log("---- start");
    for (;;) {
        LARGE_INTEGER to;
        PLIST_ENTRY e;
        to.QuadPart = (G.Up && !G.OpenWait && G.App != 1 ? -5000 : -500) * 10000LL;
        if (KeWaitForMultipleObjects(4, w, WaitAny, Executive, KernelMode, FALSE, &to, wb) == STATUS_WAIT_0)
            break;
        Flush();
        if (!G.Up && NowMs() >= G.NextTry)
            ModemUp();
        if (G.OpenWait && (G.Up || NowMs() - G.OpenSince > 20000)) {
            G.OpenWait = FALSE;
            G.Opened = TRUE;
            Simple(M_OPEN | M_DONE, G.OpenTid, S_OK);
        }
        while (!G.OpenWait && (e = ExInterlockedRemoveHeadList(&G.Host, &G.Lock)) != NULL) {
            PKT *k = CONTAINING_RECORD(e, PKT, Link);
            FromHost(k->B, k->Len);
            ExFreePoolWithTag(k, TAG);
        }
        if (!G.Up)
            continue;
        Pump();
        if (G.Lost) {
            Log("modem is gone");
            ModemDown();
            continue;
        }
        if (G.AskSim || (G.App == 1 && NowMs() >= G.NextSim))
            UpdateSim();
        if (G.AskReg)
            UpdateReg();
        if (G.AskSignal || (G.RegState >= 3 && NowMs() >= G.NextSignal))
            UpdateSignal();
        if (G.Ready == 1 && !G.WmsUp && NowMs() >= G.NextWms) {
            StartWms();
            if (G.WmsUp) {
                MSG m = SmsConfigInfo(IND_HEAD);
                Indicate(SvcSms, SMS_CONFIG, &m);
                TellUnread();
            }
        }
        if (!G.OpenWait && !IsListEmpty(&G.Host))
            KeSetEvent(&G.EvHost, IO_NO_INCREMENT, FALSE);
    }
    ModemDown();
    FreeList(&G.Out);
    while (!IsListEmpty(&G.Host))
        ExFreePoolWithTag(CONTAINING_RECORD(RemoveHeadList(&G.Host), PKT, Link), TAG);
    Log("---- stop");
    if (G.Log)
        ZwClose(G.Log);
    G.Log = NULL;
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ================ device ================ */
static NTSTATUS OnForwarded(DEVICE_OBJECT *d, IRP *irp, void *ev)
{
    if (irp->PendingReturned)
        KeSetEvent(ev, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* the adapter asks for the bus interface: MhiHost fills it in, then our channel functions go in front */
static NTSTATUS OnQueryInterface(WDFDEVICE dev, IRP *irp)
{
    IO_STACK_LOCATION *sp = IoGetCurrentIrpStackLocation(irp);
    KEVENT ev;
    NTSTATUS s;
    if (!IsEqualGUID(sp->Parameters.QueryInterface.InterfaceType, &BusGuid)) {
        IoSkipCurrentIrpStackLocation(irp);
        return IoCallDriver(WdfDeviceWdmGetAttachedDevice(dev), irp);
    }
    KeInitializeEvent(&ev, NotificationEvent, FALSE);
    IoCopyCurrentIrpStackLocationToNext(irp);
    IoSetCompletionRoutine(irp, OnForwarded, &ev, TRUE, TRUE, TRUE);
    if (IoCallDriver(WdfDeviceWdmGetAttachedDevice(dev), irp) == STATUS_PENDING)
        KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, NULL);
    s = irp->IoStatus.Status;
    if (NT_SUCCESS(s) && sp->Parameters.QueryInterface.Size >= sizeof(BUS)) {
        BUS *b = (BUS *)sp->Parameters.QueryInterface.Interface;
        if (b->Open != BusOpen) {
            G.Bus = *b;
            b->Open = BusOpen;
            b->Queue = BusQueue;
            b->Stop = BusStop;
            b->Close = BusClose;
        }
    }
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return s;
}

EVT_WDF_DEVICE_SELF_MANAGED_IO_INIT OnStart;

NTSTATUS OnStart(WDFDEVICE d)
{
    HANDLE h;
    NTSTATUS s;
    OBJECT_ATTRIBUTES oa;
    if (!G.EvQmi) {
        InitializeObjectAttributes(&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
        s = ZwCreateEvent(&G.EvQmiHandle, EVENT_ALL_ACCESS, &oa, SynchronizationEvent, FALSE);
        if (!NT_SUCCESS(s))
            return s;
        s = ObReferenceObjectByHandle(G.EvQmiHandle, EVENT_ALL_ACCESS, *ExEventObjectType, KernelMode,
                                      (void **)&G.EvQmi, NULL);
        if (!NT_SUCCESS(s)) {
            ZwClose(G.EvQmiHandle);
            G.EvQmi = NULL;
            return s;
        }
    }
    KeClearEvent(&G.EvStop);
    InitializeObjectAttributes(&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    s = PsCreateSystemThread(&h, THREAD_ALL_ACCESS, &oa, NULL, NULL, Worker, NULL);
    if (!NT_SUCCESS(s))
        return s;
    ObReferenceObjectByHandle(h, THREAD_ALL_ACCESS, NULL, KernelMode, (void **)&G.Thread, NULL);
    ZwClose(h);
    return STATUS_SUCCESS;
}

static void StopThread(void)
{
    if (!G.Thread)
        return;
    KeSetEvent(&G.EvStop, IO_NO_INCREMENT, FALSE);
    KeWaitForSingleObject(G.Thread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(G.Thread);
    G.Thread = NULL;
}

EVT_WDF_DEVICE_SELF_MANAGED_IO_FLUSH OnFlush;

void OnFlush(WDFDEVICE d)
{
    StopThread();
}

EVT_WDF_OBJECT_CONTEXT_CLEANUP OnCleanup;

void OnCleanup(WDFOBJECT o)
{
    StopThread();
    if (G.EvQmi) {
        ObDereferenceObject(G.EvQmi);
        ZwClose(G.EvQmiHandle);
        G.EvQmi = NULL;
    }
    InterlockedExchange(&G.InUse, 0);
}

EVT_WDF_DRIVER_DEVICE_ADD OnAdd;

NTSTATUS OnAdd(WDFDRIVER drv, PWDFDEVICE_INIT in)
{
    static UCHAR minor[1] = {IRP_MN_QUERY_INTERFACE};
    WDF_OBJECT_ATTRIBUTES a;
    WDF_PNPPOWER_EVENT_CALLBACKS p;
    WDFDEVICE d;
    NTSTATUS s;
    WdfFdoInitSetFilter(in);
    if (InterlockedExchange(&G.InUse, 1)) /* one modem */
        return WdfDeviceCreate(&in, WDF_NO_OBJECT_ATTRIBUTES, &d);
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&p);
    p.EvtDeviceSelfManagedIoInit = OnStart;
    p.EvtDeviceSelfManagedIoFlush = OnFlush;
    WdfDeviceInitSetPnpPowerEventCallbacks(in, &p);
    s = WdfDeviceInitAssignWdmIrpPreprocessCallback(in, OnQueryInterface, IRP_MJ_PNP, minor, 1);
    if (NT_SUCCESS(s)) {
        WDF_OBJECT_ATTRIBUTES_INIT(&a);
        a.EvtCleanupCallback = OnCleanup;
        s = WdfDeviceCreate(&in, &a, &d);
    }
    if (!NT_SUCCESS(s))
        InterlockedExchange(&G.InUse, 0);
    return s;
}

DRIVER_INITIALIZE DriverEntry;

NTSTATUS DriverEntry(PDRIVER_OBJECT o, PUNICODE_STRING r)
{
    WDF_DRIVER_CONFIG c;
    WDF_DRIVER_CONFIG_INIT(&c, OnAdd);
    KeInitializeSpinLock(&G.Lock);
    KeInitializeMutex(&G.RxBusy, 0);
    KeInitializeEvent(&G.EvStop, NotificationEvent, FALSE);
    KeInitializeEvent(&G.EvHost, SynchronizationEvent, FALSE);
    KeInitializeEvent(&G.EvRx, SynchronizationEvent, FALSE);
    InitializeListHead(&G.Host);
    InitializeListHead(&G.Out);
    InitializeListHead(&G.Later);
    G.Rssi = 99;
    G.RegState = G.RegMode = G.Radio = 1;
    G.MncLen = 2;
    return WdfDriverCreate(o, r, WDF_NO_OBJECT_ATTRIBUTES, &c, WDF_NO_HANDLE);
}
