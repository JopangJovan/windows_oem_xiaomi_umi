/* SPDX-License-Identifier: BSD-2-Clause-Patent
   qcmdmefs: answers the file system save of an external SDX55 modem (MHI channels 10/11).
   UMI project. Not made or supported by Qualcomm.

   The modem hands its file system (EFS) to the host from time to time, as a Sahara "memory debug" transfer: hello,
   table address, then the host reads the parts. Android answers with `mdm_helper` + `ks`. With no answer the modem
   software stops. The data is read and dropped: the EFS partitions of the phone are never written. Lower filter above
   its own pipe driver; every request from above passes through untouched. */
#include <ntddk.h>
#include <ntstrsafe.h>
#include <wdf.h>

#define TAG                   'fEpI'
#define IOCTL_PIPE_REGISTER   0x22000
#define IOCTL_PIPE_UNREGISTER 0x22004
#define PIPE_MAX              0x2000
#define PIECE                 2048u /* one read, always smaller than a receive buffer */
#define MAX_TABLE             512u
#define SAVE_MAX              (64u << 20)

typedef struct {
    PKEVENT Data, Up, Down;
} PIPE_EVENTS;

typedef struct {
    WDFDEVICE Dev;
    WDFIOTARGET Low;
    PKTHREAD Thread;
    KEVENT EvData, EvUp, EvDown, EvStop;
    HANDLE Log;
    ULONG LogLines, Saves;
    UCHAR *Buf;
    LONGLONG T0;
    /* transfer */
    BOOLEAN Is32, HaveTable;
    ULONG Want, Got, Entries, Entry;
    ULONGLONG At, Total;
    UCHAR Table[MAX_TABLE];
} CTX;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(CTX, GetCtx);

static LONGLONG NowMs(void)
{
    return (LONGLONG)(KeQueryInterruptTime() / 10000);
}

static void Log(CTX *c, const char *fmt, ...)
{
    char b[200];
    size_t n;
    va_list a;
    IO_STATUS_BLOCK io;
    if (!c->Log || c->LogLines++ > 2000)
        return;
    RtlStringCbPrintfA(b, sizeof b, "%8llu ", NowMs());
    RtlStringCbLengthA(b, sizeof b, &n);
    va_start(a, fmt);
    RtlStringCbVPrintfA(b + n, sizeof b - n - 2, fmt, a);
    va_end(a);
    RtlStringCbCatA(b, sizeof b, "\r\n");
    RtlStringCbLengthA(b, sizeof b, &n);
    ZwWriteFile(c->Log, NULL, NULL, NULL, &io, b, (ULONG)n, NULL, NULL);
}

static void Opt(WDF_REQUEST_SEND_OPTIONS *o)
{
    WDF_REQUEST_SEND_OPTIONS_INIT(o, 0);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(o, WDF_REL_TIMEOUT_IN_SEC(5));
}

static NTSTATUS LowIoctl(CTX *c, ULONG code, void *in, ULONG len)
{
    WDF_MEMORY_DESCRIPTOR m;
    WDF_REQUEST_SEND_OPTIONS o;
    Opt(&o);
    if (in)
        WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&m, in, len);
    return WdfIoTargetSendIoctlSynchronously(c->Low, NULL, code, in ? &m : NULL, NULL, &o, NULL);
}

static NTSTATUS Send(CTX *c, const ULONG *w, ULONG count)
{
    WDF_MEMORY_DESCRIPTOR m;
    WDF_REQUEST_SEND_OPTIONS o;
    NTSTATUS s;
    ULONG *p;
    Opt(&o);
    p = ExAllocatePool2(POOL_FLAG_NON_PAGED, count * 4, TAG);
    if (!p)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyMemory(p, w, count * 4);
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&m, p, count * 4);
    s = WdfIoTargetSendWriteSynchronously(c->Low, NULL, &m, NULL, &o, NULL);
    ExFreePoolWithTag(p, TAG);
    if (!NT_SUCCESS(s))
        Log(c, "send %x failed %08x", w[0], s);
    return s;
}

static void Reset(CTX *c)
{
    c->HaveTable = FALSE;
    c->Want = c->Got = c->Entries = c->Entry = 0;
    c->At = c->Total = 0;
}

static void Ask(CTX *c, ULONGLONG a, ULONG n)
{
    ULONG s32[4] = {0x0A, 16, (ULONG)a, n}, s64[6] = {0x11, 24, (ULONG)a, (ULONG)(a >> 32), n, 0};
    c->Want = n;
    c->Got = 0;
    if (!NT_SUCCESS(c->Is32 ? Send(c, s32, 4) : Send(c, s64, 6)))
        Reset(c);
}

static void Next(CTX *c)
{
    ULONG done[2] = {7, 8}; /* reset = everything taken */
    for (; c->Entry < c->Entries; c->Entry++, c->At = 0) {
        ULONGLONG base, len;
        if (c->Is32) {
            ULONG *t = (ULONG *)(c->Table + c->Entry * 52);
            base = t[1];
            len = t[2];
        } else {
            ULONGLONG *t = (ULONGLONG *)(c->Table + c->Entry * 64);
            base = t[1];
            len = t[2];
        }
        if (!c->At)
            Log(c, "part %u, %llu bytes", c->Entry, len);
        if (len > SAVE_MAX) {
            Log(c, "part too large");
            break;
        }
        if (c->At < len) {
            ULONG n = (ULONG)min(PIECE, len - c->At);
            ULONGLONG a = base + c->At;
            c->At += n;
            Ask(c, a, n);
            return;
        }
    }
    Send(c, done, 2);
}

static void Packet(CTX *c, const UCHAR *b, ULONG n)
{
    ULONG w[8] = {0};
    if (c->Want) { /* raw data, no header */
        if (!c->HaveTable && c->Got < MAX_TABLE)
            RtlCopyMemory(c->Table + c->Got, b, min(n, MAX_TABLE - c->Got));
        c->Got += n;
        c->Total += n;
        if (c->Got < c->Want)
            return;
        if (!c->HaveTable) {
            c->HaveTable = TRUE;
            c->Entries = c->Want / (c->Is32 ? 52 : 64);
            c->Entry = 0;
            c->At = 0;
        }
        c->Want = 0;
        Next(c);
        return;
    }
    RtlCopyMemory(w, b, min(n, sizeof w));
    if (w[0] == 1) {
        ULONG a[12] = {2, 0x30, w[2], w[3], 0, w[5]};
        Reset(c);
        c->T0 = NowMs();
        Log(c, "modem wants to save, mode %u", w[5]);
        Send(c, a, 12);
    } else if (w[0] == 9 || w[0] == 0x10) {
        ULONGLONG a, len;
        c->Is32 = w[0] == 9;
        if (c->Is32) {
            a = w[2];
            len = w[3];
        } else {
            a = w[2] | (ULONGLONG)w[3] << 32;
            len = w[4];
        }
        if (!len || len > MAX_TABLE) {
            Log(c, "table of %llu bytes refused", len);
            return;
        }
        c->HaveTable = FALSE;
        Ask(c, a, (ULONG)len);
    } else if (w[0] == 8) {
        Log(c, "save %u finished, %llu bytes in %llu ms", ++c->Saves, c->Total, NowMs() - c->T0);
        Reset(c);
    } else
        Log(c, "packet %x, %u bytes: %x %x %x", w[0], n, w[1], w[2], w[3]);
}

static void Worker(void *arg)
{
    CTX *c = arg;
    PIPE_EVENTS ev = {&c->EvData, &c->EvUp, &c->EvDown};
    NTSTATUS s;
    BOOLEAN reg = FALSE;
    void *w[4] = {&c->EvStop, &c->EvData, &c->EvUp, &c->EvDown};
    KWAIT_BLOCK wb[4];
    UNICODE_STRING nm = RTL_CONSTANT_STRING(L"\\SystemRoot\\Temp\\qcmdmefs.log");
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
        to.QuadPart = -250 * 10000LL;
        if (!reg && NT_SUCCESS(LowIoctl(c, IOCTL_PIPE_REGISTER, &ev, sizeof ev))) {
            reg = TRUE;
            Log(c, "pipe registered");
        }
        s = KeWaitForMultipleObjects(4, w, WaitAny, Executive, KernelMode, FALSE, reg ? NULL : &to, wb);
        if (s == STATUS_WAIT_0)
            break;
        if (s == STATUS_WAIT_0 + 2) {
            Log(c, "pipe up");
            Reset(c);
        }
        if (s == STATUS_WAIT_0 + 3) {
            Log(c, "pipe down");
            Reset(c);
        }
        while (reg && !KeReadStateEvent(&c->EvStop)) {
            WDF_MEMORY_DESCRIPTOR m;
            ULONG_PTR got = 0;
            WDF_REQUEST_SEND_OPTIONS o;
            Opt(&o);
            WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&m, c->Buf, PIPE_MAX);
            s = WdfIoTargetSendReadSynchronously(c->Low, NULL, &m, NULL, &o, &got);
            if (!NT_SUCCESS(s) || !got)
                break;
            Packet(c, c->Buf, (ULONG)got);
        }
    }
    if (reg)
        LowIoctl(c, IOCTL_PIPE_UNREGISTER, NULL, 0);
    Log(c, "---- stop");
    if (c->Log) {
        ZwClose(c->Log);
        c->Log = NULL;
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static void StopThread(CTX *c)
{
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
    KeClearEvent(&c->EvStop);
    InitializeObjectAttributes(&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    s = PsCreateSystemThread(&h, THREAD_ALL_ACCESS, &oa, NULL, NULL, Worker, c);
    if (!NT_SUCCESS(s))
        return s;
    ObReferenceObjectByHandle(h, THREAD_ALL_ACCESS, NULL, KernelMode, (void **)&c->Thread, NULL);
    ZwClose(h);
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
    if (c->Buf) {
        ExFreePoolWithTag(c->Buf, TAG);
        c->Buf = NULL;
    }
}

EVT_WDF_DRIVER_DEVICE_ADD OnAdd;

NTSTATUS OnAdd(WDFDRIVER drv, PWDFDEVICE_INIT in)
{
    WDF_OBJECT_ATTRIBUTES a;
    WDFDEVICE d;
    CTX *c;
    NTSTATUS s;
    WDF_PNPPOWER_EVENT_CALLBACKS p;
    WdfFdoInitSetFilter(in);
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&p);
    p.EvtDeviceSelfManagedIoInit = OnStart;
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
    KeInitializeEvent(&c->EvData, SynchronizationEvent, FALSE);
    KeInitializeEvent(&c->EvUp, SynchronizationEvent, FALSE);
    KeInitializeEvent(&c->EvDown, SynchronizationEvent, FALSE);
    KeInitializeEvent(&c->EvStop, NotificationEvent, FALSE);
    c->Buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, PIPE_MAX, TAG);
    return c->Buf ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

DRIVER_INITIALIZE DriverEntry;

NTSTATUS DriverEntry(PDRIVER_OBJECT o, PUNICODE_STRING r)
{
    WDF_DRIVER_CONFIG c;
    WDF_DRIVER_CONFIG_INIT(&c, OnAdd);
    return WdfDriverCreate(o, r, WDF_NO_OBJECT_ATTRIBUTES, &c, WDF_NO_HANDLE);
}
