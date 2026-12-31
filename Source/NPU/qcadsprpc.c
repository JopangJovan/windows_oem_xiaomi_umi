/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* qcadsprpc.sys for the Xiaomi Mi 10: programs on the compute DSP (Hexagon 698, "NPU"), ACPI\QCOM2560. Own code, not Qualcomm's driver of
 * this name; that one needs qcglink, which would take sound and sensors away from their drivers.
 * The DSP starts with the first program and then runs until the next restart: the firmware cannot be stopped safely. Calls of all programs
 * run one after the other. Log: C:\Windows\Temp\qcadsprpc.log */
#include "../Sensors/umi_sensors.h"
#include <wdf.h>
#include "npu.h"

static HANDLE g_LogHandle;
static WDFWAITLOCK g_Lock; /* everything that talks to the DSP */
static WDFDEVICE g_Dev;
static PKTHREAD g_Thread;
static KEVENT g_Stop;
static BOOLEAN g_Quiet;
static NPU_INFO g_Info = {1};

typedef struct {
    u32 Handle[8]; /* programs opened with this file handle */
} FILECTX;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(FILECTX, FileCtx)

void umi_log_init(void)
{
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    RtlInitUnicodeString(&path, L"\\SystemRoot\\Temp\\qcadsprpc.log");
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    ZwCreateFile(&g_LogHandle, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ,
                 FILE_OVERWRITE_IF, FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH, NULL, 0);
}

void umi_log(const char *fmt, ...)
{
    char buf[400];
    va_list ap;
    int len = 0;
    va_start(ap, fmt);
    const char *p = fmt;
    while (*p && len < (int)sizeof(buf) - 2) {
        if (*p == '%' && p[1]) {
            p++;
            int is_ll = 0;
            if (*p == 'l' && p[1] == 'l') {
                is_ll = 1;
                p += 2;
            }
            if (*p == 's') {
                const char *s = va_arg(ap, const char *);
                if (!s)
                    s = "(null)";
                while (*s && len < (int)sizeof(buf) - 2)
                    buf[len++] = *s++;
            } else if (*p == 'u' || *p == 'd') {
                int is_signed = (*p == 'd');
                long long v = is_ll ? va_arg(ap, long long)
                                    : (is_signed ? (long long)va_arg(ap, int) : (long long)va_arg(ap, unsigned int));
                if (is_signed && v < 0) {
                    buf[len++] = '-';
                    v = -v;
                }
                char tmp[24];
                int n = 0;
                unsigned long long uv = (unsigned long long)v;
                do {
                    tmp[n++] = (char)('0' + (uv % 10));
                    uv /= 10;
                } while (uv && n < 24);
                while (n-- > 0 && len < (int)sizeof(buf) - 2)
                    buf[len++] = tmp[n];
            } else if (*p == 'x' || *p == 'X') {
                unsigned long long v =
                    is_ll ? va_arg(ap, unsigned long long) : (unsigned long long)va_arg(ap, unsigned int);
                const char *hex = (*p == 'X') ? "0123456789ABCDEF" : "0123456789abcdef";
                char tmp[20];
                int n = 0;
                do {
                    tmp[n++] = hex[v & 0xF];
                    v >>= 4;
                } while (v && n < 20);
                while (n-- > 0 && len < (int)sizeof(buf) - 2)
                    buf[len++] = tmp[n];
            } else {
                buf[len++] = *p;
            }
            p++;
        } else {
            buf[len++] = *p++;
        }
    }
    va_end(ap);
    buf[len] = '\0';
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL, "qcadsprpc: %s", buf);
    if (g_LogHandle && KeGetCurrentIrql() == PASSIVE_LEVEL) {
        IO_STATUS_BLOCK iosb;
        ZwWriteFile(g_LogHandle, NULL, NULL, NULL, &iosb, buf, (ULONG)len, NULL, NULL);
    }
}

u8 *umi_load_fw(const char *name, u32 *out_size)
{
    WCHAR wpath[160];
    const WCHAR *prefix = NPU_FOLDER;
    u32 idx = 0;
    while (prefix[idx]) {
        wpath[idx] = prefix[idx];
        idx++;
    }
    for (u32 i = 0; name[i] && idx < 158; i++)
        wpath[idx++] = (WCHAR)name[i];
    wpath[idx] = 0;

    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE h = NULL;
    FILE_STANDARD_INFORMATION fsi;
    *out_size = 0;

    RtlInitUnicodeString(&path, wpath);
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    NTSTATUS st = ZwCreateFile(&h, FILE_GENERIC_READ | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                               FILE_SHARE_READ, FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(st))
        return NULL;

    st = ZwQueryInformationFile(h, &iosb, &fsi, sizeof(fsi), FileStandardInformation);
    if (!NT_SUCCESS(st) || fsi.EndOfFile.QuadPart <= 0 || fsi.EndOfFile.QuadPart > 8 * 1024 * 1024) {
        ZwClose(h);
        return NULL;
    }
    u32 sz = (u32)fsi.EndOfFile.QuadPart;
    u8 *buf = (u8 *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sz, UMI_TAG);
    if (!buf) {
        ZwClose(h);
        return NULL;
    }
    st = ZwReadFile(h, NULL, NULL, NULL, &iosb, buf, sz, NULL, NULL);
    ZwClose(h);
    if (!NT_SUCCESS(st) || iosb.Information != sz) {
        ExFreePoolWithTag(buf, UMI_TAG);
        return NULL;
    }
    *out_size = sz;
    return buf;
}

void umi_free_fw(u8 *buf)
{
    if (buf)
        ExFreePoolWithTag(buf, UMI_TAG);
}

static void Rx(u32 type, u32 snode, u32 sport, u32 dport, const u8 *p, u32 len)
{
    UNREFERENCED_PARAMETER(type), UNREFERENCED_PARAMETER(snode), UNREFERENCED_PARAMETER(sport);
    UNREFERENCED_PARAMETER(dport), UNREFERENCED_PARAMETER(p), UNREFERENCED_PARAMETER(len);
}

/* answers the DSP between calls */
static VOID Pump(PVOID c)
{
    LARGE_INTEGER t;
    UNREFERENCED_PARAMETER(c);
    t.QuadPart = -20 * 10000LL;
    while (KeWaitForSingleObject(&g_Stop, Executive, KernelMode, FALSE, &t) == STATUS_TIMEOUT) {
        WdfWaitLockAcquire(g_Lock, NULL);
        umi_slpi_pump();
        cdsp_rpc_poll();
        WdfWaitLockRelease(g_Lock);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* with g_Lock held */
static BOOLEAN Running(void)
{
    WDF_DEVICE_STATE ds;
    HANDLE h;
    u64 t0 = umi_now_us();
    u32 i;
    if (g_Quiet || g_Info.State)
        return !g_Quiet && g_Info.State == 1;
    g_Info.State = 2;
    WDF_DEVICE_STATE_INIT(&ds); /* the DSP cannot be started twice: no removal and no update without a restart from here on */
    ds.NotDisableable = WdfTrue;
    WdfDeviceSetDeviceState(g_Dev, &ds);
    umi_slpi_set_qrtr_rx(Rx);
    umi_slpi_set_fastrpc_rx(cdsp_rpc_rx);
    if (!umi_slpi_start())
        return FALSE;
    for (i = 0; i < 300 && !umi_fastrpc_ready(); i++) {
        umi_slpi_pump();
        umi_sleep_ms(10);
    }
    if (!umi_fastrpc_ready() || !cdsp_rpc_start())
        return FALSE;
    KeClearEvent(&g_Stop);
    if (NT_SUCCESS(PsCreateSystemThread(&h, THREAD_ALL_ACCESS, NULL, NULL, NULL, Pump, NULL))) {
        ObReferenceObjectByHandle(h, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&g_Thread, NULL);
        ZwClose(h);
    }
    g_Info.State = 1;
    g_Info.StartMs = (u32)((umi_now_us() - t0) / 1000);
    umi_log("npu: running after %u ms\n", g_Info.StartMs);
    return TRUE;
}

static NTSTATUS Open(FILECTX *f, const char *name, size_t len, u32 *out)
{
    size_t i;
    u32 k;
    for (i = 0; i < len && name[i]; i++)
        if (!((name[i] >= 'a' && name[i] <= 'z') || (name[i] >= '0' && name[i] <= '9') || name[i] == '_'))
            return STATUS_OBJECT_NAME_INVALID;
    if (!i || i == len || i > 32)
        return STATUS_OBJECT_NAME_INVALID;
    for (k = 0; k < 8 && f->Handle[k]; k++)
        ;
    if (k == 8)
        return STATUS_TOO_MANY_OPENED_FILES;
    if (!Running())
        return STATUS_DEVICE_NOT_READY;
    if (cdsp_rpc_open(name, &f->Handle[k]) || !f->Handle[k]) {
        f->Handle[k] = 0;
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }
    *out = k + 1;
    return STATUS_SUCCESS;
}

static NTSTATUS Call(FILECTX *f, const u8 *in, size_t inLen, u8 *out, size_t outLen, size_t *got)
{
    NPU_CALL c;
    size_t inNeed = sizeof c, outNeed = 8;
    u8 *copy;
    s32 rc;
    u32 i;
    if (inLen < sizeof c || outLen < 8)
        return STATUS_BUFFER_TOO_SMALL;
    RtlCopyMemory(&c, in, sizeof c);
    if (!c.Handle || c.Handle > 8 || c.Method > 255 || (c.Method > 30 && (!c.Inputs || c.Length[0] < 4)) || c.Inputs > NPU_ARGS || c.Outputs > NPU_ARGS - c.Inputs)
        return STATUS_INVALID_PARAMETER;
    for (i = 0; i < c.Inputs + c.Outputs; i++) {
        if (c.Length[i] > NPU_POOL) /* empty is allowed: a list with nothing in it */
            return STATUS_INVALID_PARAMETER;
        *(i < c.Inputs ? &inNeed : &outNeed) += (c.Length[i] + 7u) & ~7u;
    }
    if (inLen < inNeed || outLen < outNeed)
        return STATUS_BUFFER_TOO_SMALL;
    if (g_Quiet || g_Info.State != 1 || !f->Handle[c.Handle - 1])
        return STATUS_DEVICE_NOT_READY;
    if (!(copy = ExAllocatePool2(POOL_FLAG_PAGED, outNeed, UMI_TAG))) /* input and output share one buffer */
        return STATUS_INSUFFICIENT_RESOURCES;
    g_Info.Calls++;
    rc = cdsp_rpc_call(f->Handle[c.Handle - 1], c.Method, c.Length, c.Inputs, c.Outputs, in + sizeof c, copy + 8, 10000);
    if (rc == -4) /* no answer: it may still write to the buffers, so nothing more goes there */
        g_Info.State = 2;
    *(s32 *)copy = rc;
    *got = rc ? 8 : outNeed;
    RtlCopyMemory(out, copy, *got);
    ExFreePoolWithTag(copy, UMI_TAG);
    return STATUS_SUCCESS;
}

static VOID OnIoctl(WDFQUEUE q, WDFREQUEST r, size_t outLen, size_t inLen, ULONG code)
{
    FILECTX *f = FileCtx(WdfRequestGetFileObject(r));
    void *in = NULL, *out = NULL;
    size_t got = 0;
    u32 h = 0;
    NTSTATUS s = STATUS_SUCCESS;
    UNREFERENCED_PARAMETER(q);
    if (inLen)
        s = WdfRequestRetrieveInputBuffer(r, 1, &in, NULL);
    if (NT_SUCCESS(s) && outLen)
        s = WdfRequestRetrieveOutputBuffer(r, 1, &out, NULL);
    if (NT_SUCCESS(s)) {
        WdfWaitLockAcquire(g_Lock, NULL);
        switch (code) {
        case NPU_IOCTL_INFO:
            if (outLen < sizeof g_Info) {
                s = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            RtlCopyMemory(out, &g_Info, got = sizeof g_Info);
            break;
        case NPU_IOCTL_OPEN:
            if (!in || outLen < 4) {
                s = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            if (NT_SUCCESS(s = Open(f, in, inLen, &h)))
                *(u32 *)out = h, got = 4;
            break;
        case NPU_IOCTL_CALL: s = in && out ? Call(f, in, inLen, out, outLen, &got) : STATUS_BUFFER_TOO_SMALL; break;
        default: s = STATUS_INVALID_DEVICE_REQUEST;
        }
        WdfWaitLockRelease(g_Lock);
    }
    WdfRequestCompleteWithInformation(r, s, got);
}

static VOID OnCleanup(WDFFILEOBJECT o)
{
    FILECTX *f = FileCtx(o);
    WdfWaitLockAcquire(g_Lock, NULL);
    for (u32 k = 0; k < 8; k++)
        if (f->Handle[k] && g_Info.State == 1 && !g_Quiet)
            if (cdsp_rpc_close(f->Handle[k]) == -4)
                g_Info.State = 2;
    WdfWaitLockRelease(g_Lock);
}

/* power goes down (shutdown, restart): no more messages. The DSP keeps running; its firmware is loaded again at the next start. */
static NTSTATUS OnSuspend(WDFDEVICE d)
{
    UNREFERENCED_PARAMETER(d);
    if (g_Thread) {
        KeSetEvent(&g_Stop, 0, FALSE);
        KeWaitForSingleObject(g_Thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(g_Thread);
        g_Thread = NULL;
    }
    WdfWaitLockAcquire(g_Lock, NULL);
    g_Quiet = TRUE;
    WdfWaitLockRelease(g_Lock);
    return STATUS_SUCCESS;
}

static NTSTATUS OnStart(WDFDEVICE d)
{
    UNREFERENCED_PARAMETER(d);
    g_Quiet = FALSE;
    umi_log("npu: ready, memory %u\n", cdsp_rpc_memory());
    return STATUS_SUCCESS;
}

static NTSTATUS OnAdd(WDFDRIVER drv, PWDFDEVICE_INIT in)
{
    DECLARE_CONST_UNICODE_STRING(name, L"\\Device\\cdsprpc");
    DECLARE_CONST_UNICODE_STRING(link, L"\\DosDevices\\Global\\cdsprpc");
    WDF_PNPPOWER_EVENT_CALLBACKS p;
    WDF_FILEOBJECT_CONFIG f;
    WDF_OBJECT_ATTRIBUTES a;
    WDF_IO_QUEUE_CONFIG q;
    NTSTATUS s;
    UNREFERENCED_PARAMETER(drv);
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&p);
    p.EvtDeviceSelfManagedIoInit = OnStart;
    p.EvtDeviceSelfManagedIoSuspend = OnSuspend;
    p.EvtDeviceSelfManagedIoRestart = OnStart;
    WdfDeviceInitSetPnpPowerEventCallbacks(in, &p);
    WDF_FILEOBJECT_CONFIG_INIT(&f, NULL, NULL, OnCleanup);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a, FILECTX);
    a.ExecutionLevel = WdfExecutionLevelPassive;
    WdfDeviceInitSetFileObjectConfig(in, &f, &a);
    WdfDeviceInitSetIoType(in, WdfDeviceIoBuffered);
    if (!NT_SUCCESS(s = WdfDeviceInitAssignName(in, &name)))
        return s;
    WDF_OBJECT_ATTRIBUTES_INIT(&a);
    a.ExecutionLevel = WdfExecutionLevelPassive;
    if (!NT_SUCCESS(s = WdfDeviceCreate(&in, &a, &g_Dev)) || !NT_SUCCESS(s = WdfDeviceCreateSymbolicLink(g_Dev, &link)))
        return s;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&q, WdfIoQueueDispatchSequential);
    q.EvtIoDeviceControl = OnIoctl;
    return WdfIoQueueCreate(g_Dev, &q, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT d, PUNICODE_STRING r)
{
    WDF_DRIVER_CONFIG c;
    NTSTATUS s;
    KeInitializeEvent(&g_Stop, NotificationEvent, FALSE);
    WDF_DRIVER_CONFIG_INIT(&c, OnAdd);
    if (!NT_SUCCESS(s = WdfDriverCreate(d, r, WDF_NO_OBJECT_ATTRIBUTES, &c, WDF_NO_HANDLE)) ||
        !NT_SUCCESS(s = WdfWaitLockCreate(WDF_NO_OBJECT_ATTRIBUTES, &g_Lock)))
        return s;
    umi_log_init();
    return STATUS_SUCCESS;
}
