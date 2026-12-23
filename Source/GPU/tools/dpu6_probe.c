/*
 * READ-ONLY SM8250 DPU 6.0 active splash pipe probe (base = 0x0AE00000!).
 * CTL0 = +0x2000, VIG0 = +0x5000, VIG1 = +0x7000, DMA0 = +0x25000, INTF1 = +0x6B800.
 */
#include <ntddk.h>
#include <ntstrsafe.h>

static void ProbeLog(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    NTSTATUS st = RtlStringCbVPrintfA(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (!NT_SUCCESS(st)) return;
    size_t len = 0;
    RtlStringCbLengthA(buf, sizeof(buf), &len);
    if (!len) return;
    UNICODE_STRING path;
    RtlInitUnicodeString(&path, L"\\??\\C:\\Windows\\Temp\\dpu6_probe.log");
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    HANDLE h = NULL;
    IO_STATUS_BLOCK iosb;
    if (NT_SUCCESS(ZwCreateFile(&h, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb, NULL,
                                FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                FILE_OPEN_IF, FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH,
                                NULL, 0)) && h) {
        ZwWriteFile(h, NULL, NULL, NULL, &iosb, buf, (ULONG)len, NULL, NULL);
        ZwClose(h);
    }
}

static __inline ULONG R32(volatile UCHAR *base, ULONG off)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(base + off));
}

NTSTATUS DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg)
{
    UNREFERENCED_PARAMETER(drv);
    UNREFERENCED_PARAMETER(reg);

    PHYSICAL_ADDRESS pa;
    pa.QuadPart = 0x0AE00000LL;
    volatile UCHAR *m = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x85000u, PAGE_READWRITE | PAGE_NOCACHE);
    if (m) {
        ProbeLog("MDSS=0x%08x MDP=0x%08x\n", R32(m, 0x0000u), R32(m, 0x1000u));
        for (ULONG c = 0; c < 6; c++) {
            ULONG o = 0x2000u + c * 0x200u;
            ULONG top = R32(m, o + 0x14u);
            ULONG ia  = R32(m, o + 0xF4u);
            ULONG lm0 = R32(m, o + 0x00u);
            ULONG lm1 = R32(m, o + 0x04u);
            if (top || ia || lm0 || lm1) {
                ProbeLog("CTL[%u]@0x%x top=0x%08x fl=0x%08x ia=0x%08x lm0=0x%08x lm1=0x%08x ext0=0x%08x\n",
                         c, o, top, R32(m, o + 0x18u), ia, lm0, lm1, R32(m, o + 0x40u));
            }
        }
        static const ULONG kOff[8] = { 0x5000u, 0x7000u, 0x9000u, 0xB000u, 0x25000u, 0x27000u, 0x29000u, 0x2B000u };
        for (ULONG p = 0; p < 8; p++) {
            ULONG o = kOff[p];
            ULONG a = R32(m, o + 0x14u);
            if (a != 0u) {
                ProbeLog("SSPP[%u]@0x%x src0=0x%08x sz=0x%08x xy=0x%08x outSz=0x%08x outXy=0x%08x stride=0x%08x fmt=0x%08x unpack=0x%08x\n",
                         p, o, a, R32(m, o + 0x00u), R32(m, o + 0x08u), R32(m, o + 0x04u),
                         R32(m, o + 0x0Cu), R32(m, o + 0x24u), R32(m, o + 0x30u), R32(m, o + 0x34u));
            }
        }
        ProbeLog("INTF1(0x6B800) en=%u hsync=0x%08x vper=0x%08x line=%u frame=%u\n",
                 R32(m, 0x6B800u), R32(m, 0x6B804u), R32(m, 0x6B808u),
                 R32(m, 0x6B8B0u), R32(m, 0x6B8B4u));
        ProbeLog("PP0(0x71000) te_en=0x%08x autoref=0x%08x\n",
                 R32(m, 0x71000u), R32(m, 0x71030u));
        MmUnmapIoSpace((PVOID)m, 0x85000u);
    }
    return STATUS_UNSUCCESSFUL;
}
