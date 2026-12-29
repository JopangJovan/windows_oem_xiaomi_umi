/* vidpwr.sys - TEMPORARY TEST: turns on the video block (bus vote, clocks, power switches) once until reboot, in the
 * order of the Xiaomi kernel (videocc-kona.c, hfi_iris2.c), to find out whether decoding works before the same steps
 * move into qcpep. Every step is written to C:\umi-haptics\vidpwr.log before it runs. */
#include <ntddk.h>
#include <ntstrsafe.h>
#define R(b, o)    READ_REGISTER_ULONG((PULONG)((b) + (o)))
#define W(b, o, v) WRITE_REGISTER_ULONG((PULONG)((b) + (o)), (v))
static HANDLE g_h;
#ifndef LOGNAME
#define LOGNAME L"\\??\\C:\\umi-haptics\\vidpwr.log"
#endif
static VOID Out(const char *f, ...)
{
    if (!g_h)
        return;
    char b[300];
    size_t n;
    IO_STATUS_BLOCK io;
    va_list a;
    va_start(a, f);
    RtlStringCbVPrintfA(b, sizeof b, f, a);
    va_end(a);
    RtlStringCbLengthA(b, sizeof b, &n);
    ZwWriteFile(g_h, NULL, NULL, NULL, &io, b, (ULONG)n, NULL, NULL);
}

static PUCHAR Map(ULONG64 p, ULONG n)
{
    PHYSICAL_ADDRESS a;
    a.QuadPart = p;
    return MmMapIoSpaceEx(a, n, PAGE_READWRITE | PAGE_NOCACHE);
}

#pragma pack(push, 1)

typedef struct {
    USHORT slv, hdr_off, data_off, cnt, ver, rsvd[3];
} RSC_HDR;

typedef struct {
    UCHAR id[8];
    ULONG prio[2];
    ULONG addr;
    USHORT len, off;
} ENT_HDR;

#pragma pack(pop)
#ifdef UMI_MERGED
#define DONE \
    (R(c, 0x3C) & (1u << 16)) /* the command itself says when it is done; these slots do not set the interrupt bit */
#define FIRST_TCS 5           /* at boot slots 0 and 1 belong to qcpep, and 7 is used by umi-audio and umi-sensors */
#else
#define FIRST_TCS 0
#define DONE      (R(tcs, 4) & (1u << id))
#endif
static ULONG Find(PUCHAR db, const char *nm)
{
    PUCHAR data = db + 8 + 8 * sizeof(RSC_HDR) + 8;
    if (db[4] != 0xDB || db[5] != 0x30 || db[6] != 3 || db[7] != 0x0C)
        return 0;
    for (ULONG i = 0; i < 8; ++i) {
        RSC_HDR *h = (RSC_HDR *)(db + 8 + i * sizeof *h);
        for (ULONG j = 0; j < h->cnt; ++j) {
            ENT_HDR *e = (ENT_HDR *)(data + h->hdr_off + j * sizeof *e);
            ULONG k = 0;
            while (k < 8 && nm[k] && e->id[k] == (UCHAR)nm[k])
                ++k;
            if (k < 8 && (nm[k] || e->id[k]))
                continue;
            PUCHAR v = data + h->data_off + e->off;
            Out("%s addr=%05x unit=%u width=%u vcd=%u\r\n", nm, e->addr, e->len >= 4 ? *(UNALIGNED ULONG *)v : 0,
                e->len >= 6 ? *(UNALIGNED USHORT *)(v + 4) : 0, e->len >= 7 ? v[6] : 0);
            return e->addr;
        }
    }
    Out("%s not found\r\n", nm);
    return 0;
}

static VOID Send(PUCHAR tcs, const char *nm, ULONG addr, ULONG v)
{
    ULONG id, t;
    PUCHAR c;
    for (id = FIRST_TCS; id < FIRST_TCS + 2; ++id)
        if (R(tcs + id * 0x2A0, 0x18))
            break;
    if (id == FIRST_TCS + 2) {
        Out("busy\r\n");
        return;
    }
    c = tcs + id * 0x2A0;
    W(c, 0x30, 8 | (1u << 8) | (1u << 16));
    W(c, 0x34, addr);
    W(c, 0x38, v);
    W(c, 0x10, 1);
    W(c, 0x1C, 1);
    W(c, 0x14, 0);
    W(c, 0x14, 1u << 16);
    W(c, 0x14, (1u << 16) | (1u << 24));
    for (t = 0; t < 10000 && !DONE; ++t)
        KeStallExecutionProcessor(10);
    Out("sent %s=%08x in %u us%s\r\n", nm, v, t * 10, t >= 10000 ? " TIMEOUT" : "");
    W(c, 0x1C, 0);
    W(c, 0x10, 0);
    W(c, 0x14, 0);
    W(c, 0x30, 0);
    W(c, 0x34, 0);
    W(c, 0x38, 0);
    W(tcs, 8, 1u << id);
}

static BOOLEAN Wait(PUCHAR b, ULONG o, ULONG mask, ULONG want, const char *nm)
{
    ULONG t;
    for (t = 0; t < 2000 && (R(b, o) & mask) != want; ++t)
        KeStallExecutionProcessor(5);
    Out("  %s: %08x after %u us%s\r\n", nm, R(b, o), t * 5, t >= 2000 ? " TIMEOUT" : "");
    return t < 2000;
}

#define SET(b, o, m) W(b, o, R(b, o) | (m))
#define CLR(b, o, m) W(b, o, R(b, o) & ~(m))

NTSTATUS DriverEntry(PDRIVER_OBJECT d, PUNICODE_STRING r)
{
    UNREFERENCED_PARAMETER(d);
    UNREFERENCED_PARAMETER(r);
    UNICODE_STRING n;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io;
    PUCHAR dict, m = NULL, rsc = NULL, db = NULL, g = NULL, v = NULL, x = NULL;
    ULONG pa = 0, len = 0, a[2];
    RtlInitUnicodeString(&n, LOGNAME);
    InitializeObjectAttributes(&oa, &n, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateFile(&g_h, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &io, NULL, FILE_ATTRIBUTE_NORMAL,
                                 FILE_SHARE_READ, FILE_OVERWRITE_IF,
                                 FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE | FILE_WRITE_THROUGH, NULL, 0)))
        g_h = NULL;
    if ((dict = Map(0xC3F0000, 0x1000))) {
        pa = R(dict, 0xC);
        len = R(dict, 0x10);
        MmUnmapIoSpace(dict, 0x1000);
    }
    if (!pa || pa == ~0u)
        pa = 0x80820000;
    if (!len || len > 0x20000)
        len = 0x20000;
    m = Map(pa, 0x20000);
    rsc = Map(0x18220000, 0x4000);
    g = Map(0x10B000, 0x1000);
    v = Map(0xABF0000, 0x1000);
    x = Map(0xAA00000, 0x100000);
    db = ExAllocatePool2(POOL_FLAG_NON_PAGED, 0x20000, 'dviV');
    if (!m || !rsc || !g || !v || !x || !db)
        goto out;
    for (ULONG t = 0; t < len; t += 4)
        *(ULONG *)(db + t) = R(m, t);
    a[0] = Find(db, "MM2");
    a[1] = Find(db, "MM3");
    if (!a[0] || !a[1])
        goto out;
#define VOTE(x, y) ((1u << 30) | (1u << 29) | ((x) << 14) | (y))
    Send(rsc + 0xD00, "MM2", a[0], VOTE(0, 0x3FFF));
    Send(rsc + 0xD00, "MM3", a[1], VOTE(0, 0x3FFF));
    Out("1 gcc clocks\r\n");
    SET(g, 4, 1);
    SET(g, 0x3C, 1);
    KeStallExecutionProcessor(50);
    Out("  ahb=%08x xo=%08x axi0=%08x\r\n", R(g, 4), R(g, 0x3C), R(g, 0x24));
    Out("2 videocc\r\n");
    Out("  ahb=%08x xo=%08x pll0=%08x gdsc c=%08x 0=%08x\r\n", R(v, 0xE58), R(v, 0xEEC), R(v, 0x42C), R(v, 0xBF8),
        R(v, 0xD18));
    SET(v, 0xE58, 1);
    SET(v, 0xEEC, 1);
    Out("3 gdsc mvs0c\r\n");
    CLR(v, 0xBF8, 1);
    if (!Wait(v, 0xBF8, 1u << 31, 1u << 31, "mvs0c on"))
        goto out;
    Out("4 resets\r\n");
    SET(g, 0x24, 4);
    SET(v, 0xC34, 4);
    KeStallExecutionProcessor(200);
    CLR(g, 0x24, 4);
    CLR(v, 0xC34, 4);
    KeStallExecutionProcessor(200);
    Out("5 axi0\r\n");
    SET(g, 0x24, 1);
    Wait(g, 0x24, 1u << 31, 0, "axi0 on");
    Out("6 pll0 720 MHz\r\n");
    {
        PUCHAR p = v + 0x42C;
        if ((R(p, 0) & 7) != 7 || !(R(p, 0x38) & 1)) {
            W(p, 0x04, 0x25);
            W(p, 0x08, 0x44);
            W(p, 0x40, 0x8000);
            W(p, 0x18, 0x20485699);
            W(p, 0x1C, 0x2261);
            W(p, 0x20, 0x329A699C);
            W(p, 0x0C, 0);
            W(p, 0x10, 0x805);
            W(p, 0x14, 0);
            SET(p, 0, 1u << 23);
            CLR(p, 0, 1);
            W(p, 0x38, 0);
            SET(p, 0, 4);
            KeStallExecutionProcessor(10);
            W(p, 0x38, 1);
            if (!Wait(p, 0, 1u << 31, 1u << 31, "pll lock"))
                goto out;
            SET(p, 0x0C, 7);
            SET(p, 0, 1);
        }
        Out("  mode=%08x l=%x\r\n", R(p, 0), R(p, 4));
    }
    Out("7 core clock source\r\n");
    W(v, 0xB98, 0x100101);
    SET(v, 0xB94, 1);
    Wait(v, 0xB94, 1, 0, "source set");
    Out("8 mvs0c clock\r\n");
    SET(v, 0xC34, 1);
    Wait(v, 0xC34, 1u << 31, 0, "mvs0c clk on");
    Out("9 gdsc mvs0\r\n");
    CLR(v, 0xD18, 1);
    if (!Wait(v, 0xD18, 1u << 31, 1u << 31, "mvs0 on"))
        goto out;
    SET(v, 0xD34, 1);
    Wait(v, 0xD34, 1u << 31, 0, "mvs0 clk on");
    Out("  div c=%x 0=%x\r\n", R(v, 0xC54), R(v, 0xD54));
    Out("9b core power switch: hardware mode (the video firmware turns the decoder core on and off; Android: regulator mode FAST)\r\n");
    SET(v, 0xD18, 2);
    KeStallExecutionProcessor(50);
    Out("  gdsc 0=%08x core status b0080=%08x\r\n", R(v, 0xD18), R(x, 0xB0080));
    Out("9c keep memory and registers powered on all three clocks (Android: CLKFLAG_RETAIN_PERIPH and RETAIN_MEM, bits 13 and 14)\r\n");
    SET(g, 0x24, 0x6000);
    SET(v, 0xC34, 0x6000);
    SET(v, 0xD34, 0x6000);
    Out("  axi0=%08x c=%08x 0=%08x\r\n", R(g, 0x24), R(v, 0xC34), R(v, 0xD34));
    Out("10 read the video registers\r\n");
    Out("  ctrl_init=%08x ctrl_status=%08x\r\n", R(x, 0xA0048), R(x, 0xA004C));
    Out("  wrapper b0000=%08x b000c=%08x\r\n", R(x, 0xB0000), R(x, 0xB000C));
    Out("done\r\n");
out:
    if (m)
        MmUnmapIoSpace(m, 0x20000);
    if (rsc)
        MmUnmapIoSpace(rsc, 0x4000);
    if (g)
        MmUnmapIoSpace(g, 0x1000);
    if (v)
        MmUnmapIoSpace(v, 0x1000);
    if (x)
        MmUnmapIoSpace(x, 0x100000);
    if (db)
        ExFreePool(db);
    if (g_h)
        ZwClose(g_h);
    return STATUS_UNSUCCESSFUL;
}
