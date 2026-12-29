/* cdsptest.sys: test only. Starts Xiaomi's signed CDSP firmware (Hexagon 698) the way umi-sensors starts the SLPI and
 * lists what it announces. Started by hand (sc start); stays loaded until restart. */
#include "umi_sensors.h"
static HANDLE g_LogHandle = NULL;

void umi_log_init(void)
{
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    RtlInitUnicodeString(&path, L"\\??\\C:\\umi-haptics\\cdsp7.log");
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    ZwCreateFile(&g_LogHandle, FILE_GENERIC_WRITE | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                 FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OVERWRITE_IF,
                 FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH, NULL, 0);
}

void umi_log_close(void)
{
    if (g_LogHandle) {
        ZwClose(g_LogHandle);
        g_LogHandle = NULL;
    }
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
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL, "cdsp: %s", buf);
    if (g_LogHandle && KeGetCurrentIrql() == PASSIVE_LEVEL) {
        IO_STATUS_BLOCK iosb;
        ZwWriteFile(g_LogHandle, NULL, NULL, NULL, &iosb, buf, (ULONG)len, NULL, NULL);
    }
}

u8 *umi_load_fw(const char *name, u32 *out_size)
{
    WCHAR wpath[160];
    const WCHAR *prefix = L"\\??\\C:\\umi-haptics\\cdsp\\";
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

static ULONG g_n;

static void rx(u32 type, u32 snode, u32 sport, u32 dport, const u8 *p, u32 len)
{
    if (g_n++ < 80) {
        u32 w[5] = {0};
        RtlCopyMemory(w, p, len < 20 ? len : 20);
        umi_log("cdsp: qrtr type %u from %u:%x len %u: %x %x %x %x %x\n", type, snode, sport, len, w[0], w[1], w[2],
                w[3], w[4]);
    }
}

void cdsp_rpc_rx(const u8 *, u32);
void cdsp_rpc_info(void);
void cdsp_rpc_poll(void);

static VOID Work(PVOID c)
{
    BOOLEAN ok, was = FALSE;
    umi_slpi_set_qrtr_rx(rx);
    umi_slpi_set_fastrpc_rx(cdsp_rpc_rx);
    ok = umi_slpi_start();
    umi_log("cdsp: start -> %u\n", ok);
    if (ok)
        for (;;) {
            umi_slpi_pump();
            cdsp_rpc_poll();
            if (!was && umi_fastrpc_ready()) {
                was = TRUE;
                umi_log("cdsp: FastRPC channel open\n");
                cdsp_rpc_info();
            }
            umi_sleep_ms(10);
        }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT d, PUNICODE_STRING r)
{
    HANDLE h;
    NTSTATUS st;
    umi_log_init();
    umi_log("cdsptest 7\n");
    st = PsCreateSystemThread(&h, THREAD_ALL_ACCESS, NULL, NULL, NULL, Work, NULL);
    if (NT_SUCCESS(st))
        ZwClose(h);
    return st;
} /* no unload routine: the thread lives here */
