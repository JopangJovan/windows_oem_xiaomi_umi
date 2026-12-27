/*
 * Open-source UMI FTS521 Bitbang I2C Touchscreen Driver (KMDF 1.31 + VHF)
 * Hardware: Xiaomi Mi 10 (umi, SM8250)
 *   TLMM SOUTH: 0x0F500000 (0x80000)
 *   GPIO 36 = SDA, GPIO 37 = SCL, GPIO 38 = RESET, GPIO 39 = IRQ (active-low), GPIO 69 = AVDD 3.3V
 *   I2C addr = 0x49 (7-bit)
 * Logs full FTS521 boot/FIFO diagnostics to C:\Windows\Temp\umi-touch.log
 */
#include <ntddk.h>
#include <wdf.h>
#include <vhf.h>
#include <ntstrsafe.h>

#define TLMM_GPIO_CFG(n)    ((n) * 0x1000u + 0x00u)
#define TLMM_GPIO_INOUT(n)  ((n) * 0x1000u + 0x04u)

#define GPIO_SDA   36u
#define GPIO_SCL   37u
#define GPIO_RST   38u
#define GPIO_IRQ   39u
#define GPIO_AVDD  69u

#define FTS_I2C_ADDR 0x49u
#define MAX_CONTACTS 10u
#define MAX_X        1079u
#define MAX_Y        2339u

/* Standard Windows 11 10-finger HID Touch Screen Descriptor (Report ID 1 Input, Report ID 2 Feature) */
static const UCHAR g_HidReportDesc[] = {
    0x05, 0x0D,                    /* Usage Page (Digitizer) */
    0x09, 0x04,                    /* Usage (Touch Screen) */
    0xA1, 0x01,                    /* Collection (Application) */
    0x85, 0x01,                    /*   Report ID (1) */
    0x09, 0x22,                    /*   Usage (Finger) */
    0xA1, 0x02,                    /*   Collection (Logical) */
    0x09, 0x42,                    /*     Usage (Tip Switch) */
    0x09, 0x32,                    /*     Usage (In Range) */
    0x15, 0x00,                    /*     Logical Minimum (0) */
    0x25, 0x01,                    /*     Logical Maximum (1) */
    0x75, 0x01,                    /*     Report Size (1) */
    0x95, 0x02,                    /*     Report Count (2) */
    0x81, 0x02,                    /*     Input (Data,Var,Abs) */
    0x95, 0x06,                    /*     Report Count (6) padding */
    0x81, 0x03,                    /*     Input (Const,Var,Abs) */
    0x75, 0x08,                    /*     Report Size (8) */
    0x09, 0x51,                    /*     Usage (Contact Identifier) */
    0x95, 0x01,                    /*     Report Count (1) */
    0x25, 0x0A,                    /*     Logical Maximum (10) */
    0x81, 0x02,                    /*     Input (Data,Var,Abs) */
    0x05, 0x01,                    /*     Usage Page (Generic Desktop) */
    0x26, 0x37, 0x04,              /*     Logical Maximum (1079) */
    0x75, 0x10,                    /*     Report Size (16) */
    0x55, 0x00,                    /*     Unit Exponent (0) */
    0x65, 0x00,                    /*     Unit (None) */
    0x09, 0x30,                    /*     Usage (X) */
    0x35, 0x00,                    /*     Physical Minimum (0) */
    0x46, 0x37, 0x04,              /*     Physical Maximum (1079) */
    0x95, 0x01,                    /*     Report Count (1) */
    0x81, 0x02,                    /*     Input (Data,Var,Abs) */
    0x26, 0x23, 0x09,              /*     Logical Maximum (2339) */
    0x46, 0x23, 0x09,              /*     Physical Maximum (2339) */
    0x09, 0x31,                    /*     Usage (Y) */
    0x81, 0x02,                    /*     Input (Data,Var,Abs) */
    0xC0,                          /*   End Collection */
    0x05, 0x0D,                    /*   Usage Page (Digitizer) */
    0x55, 0x0C,                    /*   Unit Exponent (-4 -> 100us) */
    0x66, 0x01, 0x10,              /*   Unit (Seconds) */
    0x47, 0xFF, 0xFF, 0x00, 0x00,  /*   Physical Maximum (65535) */
    0x27, 0xFF, 0xFF, 0x00, 0x00,  /*   Logical Maximum (65535) */
    0x75, 0x10,                    /*   Report Size (16) */
    0x95, 0x01,                    /*   Report Count (1) */
    0x09, 0x56,                    /*   Usage (Scan Time) */
    0x81, 0x02,                    /*   Input (Data,Var,Abs) */
    0x09, 0x54,                    /*   Usage (Contact Count) */
    0x95, 0x01,                    /*   Report Count (1) */
    0x75, 0x08,                    /*   Report Size (8) */
    0x15, 0x00,                    /*   Logical Minimum (0) */
    0x25, 0x0A,                    /*   Logical Maximum (10) */
    0x81, 0x02,                    /*   Input (Data,Var,Abs) */
    0x85, 0x02,                    /*   Report ID (2) */
    0x09, 0x55,                    /*   Usage (Contact Count Maximum) */
    0x75, 0x08,                    /*   Report Size (8) */
    0x95, 0x01,                    /*   Report Count (1) */
    0x25, 0x0A,                    /*   Logical Maximum (10) */
    0xB1, 0x02,                    /*   Feature (Data,Var,Abs) */
    0xC0                           /* End Collection */
};

#pragma pack(push, 1)
typedef struct _TOUCH_HID_REPORT {
    UCHAR  ReportId;      /* 1 */
    UCHAR  TipSwitch;     /* bit 0 = TipSwitch, bit 1 = InRange */
    UCHAR  ContactId;     /* 0..9 */
    USHORT X;             /* 0..1079 */
    USHORT Y;             /* 0..2339 */
    USHORT ScanTime;      /* 100us units */
    UCHAR  ContactCount;  /* 1 */
} TOUCH_HID_REPORT;
#pragma pack(pop)

typedef struct _TOUCH_CTX {
    WDFDEVICE Device;
    VHFHANDLE Vhf;
    PUCHAR    Tlmm;
    ULONG     TlmmSize;
    PKTHREAD  Thread;
    KEVENT    StopEvent;
    volatile LONG Running;
    ULONG     Polls;
    ULONG     Events;
    ULONG     Reports;
    ULONG     BusErrors;
    ULONG     LogEvents;
    USHORT    SlotX[MAX_CONTACTS];
    USHORT    SlotY[MAX_CONTACTS];
    ULONG     ActiveMask;
    ULONG     DownLogs;      /* first positions written to the log, to check the edges */
    ULONG     Suspect;       /* an event may have been lost: a finger could be stuck */
} TOUCH_CTX, *PTOUCH_CTX;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(TOUCH_CTX, GetTouchCtx)

static void TouchLog(const char *fmt, ...)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return;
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
    RtlInitUnicodeString(&path, L"\\??\\C:\\Windows\\Temp\\umi-touch.log");
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    HANDLE h = NULL;
    IO_STATUS_BLOCK iosb;
    st = ZwCreateFile(&h, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb, NULL,
                      FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                      FILE_OPEN_IF, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (NT_SUCCESS(st) && h) {
        ZwWriteFile(h, NULL, NULL, NULL, &iosb, buf, (ULONG)len, NULL, NULL);
        ZwClose(h);
    }
}

static void SleepMs(ULONG ms)
{
    LARGE_INTEGER li;
    li.QuadPart = -(LONGLONG)ms * 10000LL;
    KeDelayExecutionThread(KernelMode, FALSE, &li);
}

static __inline ULONG TlmmRead(PTOUCH_CTX c, ULONG off)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(c->Tlmm + off));
}

static __inline void TlmmWrite(PTOUCH_CTX c, ULONG off, ULONG val)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(c->Tlmm + off), val);
    KeMemoryBarrier();
}

static void GpioSetOut(PTOUCH_CTX c, ULONG pin, BOOLEAN high)
{
    TlmmWrite(c, TLMM_GPIO_INOUT(pin), high ? 2u : 0u);
    TlmmWrite(c, TLMM_GPIO_CFG(pin), 0x200u); /* func=0, OE=1, 2mA */
}

static void GpioSetInPullUp(PTOUCH_CTX c, ULONG pin)
{
    TlmmWrite(c, TLMM_GPIO_CFG(pin), 0x003u); /* func=0, OE=0, PULL_UP */
}

static BOOLEAN GpioRead(PTOUCH_CTX c, ULONG pin)
{
    return (TlmmRead(c, TLMM_GPIO_INOUT(pin)) & 1u) != 0;
}

/* Open-drain bitbang I2C on GPIO 36 (SDA) / GPIO 37 (SCL) */
static ULONG g_I2cDelayUs = 5; /* 5 us during setup, 2 us (about 150 kHz, the panel allows 400) while reading touches */
static __inline void I2cDelay(void) { KeStallExecutionProcessor(g_I2cDelayUs); }
static __inline void SdaHi(PTOUCH_CTX c) { GpioSetInPullUp(c, GPIO_SDA); }
static __inline void SdaLo(PTOUCH_CTX c) { GpioSetOut(c, GPIO_SDA, FALSE); }
static __inline void SclHi(PTOUCH_CTX c)
{
    GpioSetInPullUp(c, GPIO_SCL);
    for (ULONG i = 0; i < 200u; i++) {
        if (GpioRead(c, GPIO_SCL)) break;
        KeStallExecutionProcessor(1);
    }
}
static __inline void SclLo(PTOUCH_CTX c) { GpioSetOut(c, GPIO_SCL, FALSE); }

static void I2cStart(PTOUCH_CTX c)
{
    SdaHi(c); SclHi(c); I2cDelay();
    SdaLo(c); I2cDelay();
    SclLo(c); I2cDelay();
}

static void I2cStop(PTOUCH_CTX c)
{
    SdaLo(c); I2cDelay();
    SclHi(c); I2cDelay();
    SdaHi(c); I2cDelay();
}

static void I2cBusRecover(PTOUCH_CTX c)
{
    SdaHi(c);
    for (ULONG i = 0; i < 9u; i++) {
        SclLo(c); I2cDelay();
        SclHi(c); I2cDelay();
    }
    I2cStop(c);
}

static BOOLEAN I2cWriteByte(PTOUCH_CTX c, UCHAR b)
{
    for (int i = 7; i >= 0; i--) {
        if (b & (1u << i)) SdaHi(c); else SdaLo(c);
        I2cDelay();
        SclHi(c); I2cDelay();
        SclLo(c); I2cDelay();
    }
    SdaHi(c); I2cDelay();
    SclHi(c); I2cDelay();
    BOOLEAN ack = !GpioRead(c, GPIO_SDA);
    SclLo(c); I2cDelay();
    return ack;
}

static UCHAR I2cReadByte(PTOUCH_CTX c, BOOLEAN sendAck)
{
    UCHAR b = 0;
    SdaHi(c);
    for (int i = 7; i >= 0; i--) {
        I2cDelay();
        SclHi(c); I2cDelay();
        if (GpioRead(c, GPIO_SDA)) b |= (UCHAR)(1u << i);
        SclLo(c);
    }
    if (sendAck) SdaLo(c); else SdaHi(c);
    I2cDelay();
    SclHi(c); I2cDelay();
    SclLo(c); I2cDelay();
    SdaHi(c);
    return b;
}

static NTSTATUS FtsXfer(PTOUCH_CTX c, const UCHAR *tx, ULONG txLen, UCHAR *rx, ULONG rxLen)
{
    if (txLen > 0) {
        I2cStart(c);
        if (!I2cWriteByte(c, (UCHAR)((FTS_I2C_ADDR << 1) | 0u))) {
            I2cStop(c);
            return STATUS_IO_DEVICE_ERROR;
        }
        for (ULONG i = 0; i < txLen; i++) {
            if (!I2cWriteByte(c, tx[i])) {
                I2cStop(c);
                return STATUS_IO_DEVICE_ERROR;
            }
        }
        if (rxLen == 0) {
            I2cStop(c);
            return STATUS_SUCCESS;
        }
    }
    if (rxLen > 0) {
        I2cStart(c);
        if (!I2cWriteByte(c, (UCHAR)((FTS_I2C_ADDR << 1) | 1u))) {
            I2cStop(c);
            return STATUS_IO_DEVICE_ERROR;
        }
        for (ULONG i = 0; i < rxLen; i++) {
            rx[i] = I2cReadByte(c, (i + 1u) < rxLen);
        }
        I2cStop(c);
    }
    return STATUS_SUCCESS;
}

static VOID EvtVhfGetFeature(PVOID VhfClientContext, VHFOPERATIONHANDLE VhfOperationHandle,
                             PVOID VhfOperationContext, PHID_XFER_PACKET HidTransferPacket)
{
    UNREFERENCED_PARAMETER(VhfClientContext);
    UNREFERENCED_PARAMETER(VhfOperationContext);
    NTSTATUS st = STATUS_INVALID_DEVICE_REQUEST;
    if (HidTransferPacket && HidTransferPacket->reportId == 2u && HidTransferPacket->reportBufferLen >= 2u) {
        HidTransferPacket->reportBuffer[0] = 2u;
        HidTransferPacket->reportBuffer[1] = (UCHAR)MAX_CONTACTS;
        st = STATUS_SUCCESS;
    }
    VhfAsyncOperationComplete(VhfOperationHandle, st);
}

static void FtsSubmitReport(PTOUCH_CTX c, UCHAR id, BOOLEAN down, USHORT x, USHORT y,
                            USHORT scanTime, UCHAR contactCount)
{
    if (!c->Vhf) return;
    TOUCH_HID_REPORT rpt;
    RtlZeroMemory(&rpt, sizeof(rpt));
    rpt.ReportId     = 1;
    rpt.TipSwitch    = down ? 0x03u : 0x00u; /* TipSwitch | InRange */
    rpt.ContactId    = id;
    rpt.X            = x;
    rpt.Y            = y;
    rpt.ScanTime     = scanTime;
    rpt.ContactCount = contactCount;

    HID_XFER_PACKET pkt;
    pkt.reportBuffer    = (PUCHAR)&rpt;
    pkt.reportBufferLen = sizeof(rpt);
    pkt.reportId        = 1;
    NTSTATUS st = VhfReadReportSubmit(c->Vhf, &pkt);
    if (NT_SUCCESS(st)) c->Reports++;
}

static void EnableVddBoostVreg(void)
{
    PHYSICAL_ADDRESS paCore, paOwn, paObs;
    paCore.QuadPart = 0x0C440000LL;
    paOwn.QuadPart  = 0x0C40A000LL;
    paObs.QuadPart  = 0x0E600000LL;
    PUCHAR spmiCore = (PUCHAR)MmMapIoSpace(paCore, 0x2000u, MmNonCached);
    PUCHAR spmiOwn  = (PUCHAR)MmMapIoSpace(paOwn, 0x1000u, MmNonCached);
    PUCHAR spmiObs  = (PUCHAR)MmMapIoSpace(paObs, 0x10000u, MmNonCached);
    if (spmiCore && spmiOwn && spmiObs) {
        ULONG ch = READ_REGISTER_ULONG((PULONG)(spmiCore + 4)) & 0x7FFu;
        ULONG apid = 0xFFFFu, owner = 0xFFu;
        for (ULONG i = 0; i < ch && i < 512u; i++) {
            ULONG m = READ_REGISTER_ULONG((PULONG)(spmiCore + 0x900u + 4u * i));
            if (m && (((m >> 8) & 0xFFFu) == 0x2C4u)) {
                ULONG ow = READ_REGISTER_ULONG((PULONG)(spmiOwn + 0x700u + 4u * i)) & 7u;
                if (apid == 0xFFFFu || ow == 0) { apid = i; owner = ow; }
            }
        }
        TouchLog("VDD_BOOST(PM8150B_GPIO5 0x2C4): apid=%u owner=%u\n", apid, owner);
        if (apid != 0xFFFFu && owner == 0) {
            PHYSICAL_ADDRESS paWr;
            paWr.QuadPart = (LONGLONG)(0x0C600000ULL + 0x10000ULL * apid);
            PUCHAR wr = (PUCHAR)MmMapIoSpace(paWr, 0x1000u, MmNonCached);
            if (wr) {
                /* Set PM8150B GPIO 5 OUTPUT HIGH (0x44=0x80, 0x40=0x01, 0x45=0x01, 0x46=0x80) */
                const UCHAR seq[4][2] = { {0x44, 0x80}, {0x40, 0x01}, {0x45, 0x01}, {0x46, 0x80} };
                for (int s = 0; s < 4; s++) {
                    WRITE_REGISTER_ULONG((PULONG)(wr + 0x10), (ULONG)seq[s][1]);
                    WRITE_REGISTER_ULONG((PULONG)(wr + 0x00), (ULONG)seq[s][0] << 4);
                    for (ULONG t = 0; t < 5000u; t++) {
                        if (READ_REGISTER_ULONG((PULONG)(wr + 8)) & 1u) break;
                        KeStallExecutionProcessor(1);
                    }
                }
                MmUnmapIoSpace(wr, 0x1000u);
                /* Verify readback via observer */
                PUCHAR slot = spmiObs + 0x80u * apid;
                WRITE_REGISTER_ULONG((PULONG)slot, (1u << 27) | (0x44u << 4));
                for (ULONG t = 0; t < 5000u; t++) {
                    if (READ_REGISTER_ULONG((PULONG)(slot + 8)) & 1u) break;
                    KeStallExecutionProcessor(1);
                }
                UCHAR v44 = (UCHAR)(READ_REGISTER_ULONG((PULONG)(slot + 0x18)) & 0xFFu);
                TouchLog("VDD_BOOST ENABLED! readback reg 0x44=%02x (expect 80)\n", v44);
            }
        }
    }
    if (spmiObs)  MmUnmapIoSpace(spmiObs, 0x10000u);
    if (spmiOwn)  MmUnmapIoSpace(spmiOwn, 0x1000u);
    if (spmiCore) MmUnmapIoSpace(spmiCore, 0x2000u);
}

/* The panel firmware ignores or delays touches in "grip" zones: type 0 = corners, 1 = edges, 2 = dead zone, each with 4 rectangles
   (Xiaomi's fts.c: fts_set_grip_rect, command C0 0C; C1 12 reads one back). Android sets them for its own gestures. Windows needs the
   edges (swipe from the edge, taskbar, corners), so all of them are set to an empty rectangle. Kept in RAM only, so repeat after a panel reset. */
static void FtsClearGripZones(PTOUCH_CTX c, BOOLEAN log)
{
    const UCHAR mode[4] = { 0xC0, 0x08, 0x00, 0x00 }; /* no game mode, direction 0 */
    NTSTATUS st = FtsXfer(c, mode, 4, NULL, 0);
    SleepMs(20);
    if (log) TouchLog("GRIP mode st=%08x\n", st);
    for (UCHAR type = 0; type < 3u; type++) {
        for (UCHAR pos = 0; pos < 4u; pos++) {
            const UCHAR get[4] = { 0xC1, 0x12, type, pos };
            UCHAR set[12] = { 0xC0, 0x0C, type, pos }, a[8] = {0}, b[8] = {0};
            NTSTATUS s1 = FtsXfer(c, get, 4, a, 8), s2 = STATUS_SUCCESS;
            ULONG tries = 0, left = 0;
            for (ULONG i = 0; i < 8u; i++) left |= a[i];
            /* the panel drops a command that comes too soon after the previous one: check it and repeat */
            while (left && tries < 8u) {
                tries++;
                s2 = FtsXfer(c, set, 12, NULL, 0);
                SleepMs(20);
                if (!NT_SUCCESS(FtsXfer(c, get, 4, b, 8))) continue;
                left = 0;
                for (ULONG i = 0; i < 8u; i++) left |= b[i];
            }
            if (log || left) TouchLog("GRIP type=%u pos=%u st=%08x/%08x before %02x %02x %02x %02x %02x %02x %02x %02x tries=%u %s\n", type, pos, s1, s2,
                     a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], tries, left ? "STILL ON" : "off");
        }
    }
}

static void FtsInitAndLog(PTOUCH_CTX c)
{
    TouchLog("=== umi-touch open-source v1.1 starting ===\n");
    EnableVddBoostVreg();
    SleepMs(20);
    TouchLog("BEFORE: g36=%08x/%08x g37=%08x/%08x g38=%08x/%08x g39=%08x/%08x g69=%08x/%08x\n",
             TlmmRead(c, TLMM_GPIO_CFG(36)), TlmmRead(c, TLMM_GPIO_INOUT(36)),
             TlmmRead(c, TLMM_GPIO_CFG(37)), TlmmRead(c, TLMM_GPIO_INOUT(37)),
             TlmmRead(c, TLMM_GPIO_CFG(38)), TlmmRead(c, TLMM_GPIO_INOUT(38)),
             TlmmRead(c, TLMM_GPIO_CFG(39)), TlmmRead(c, TLMM_GPIO_INOUT(39)),
             TlmmRead(c, TLMM_GPIO_CFG(69)), TlmmRead(c, TLMM_GPIO_INOUT(69)));

    /* Ensure AVDD (GPIO 69) HIGH, IRQ (GPIO 39) input pull-up, SDA/SCL high */
    GpioSetOut(c, GPIO_AVDD, TRUE);
    GpioSetInPullUp(c, GPIO_IRQ);
    SdaHi(c);
    SclHi(c);
    SleepMs(15);

    /* Hardware reset pulse on GPIO 38 */
    GpioSetOut(c, GPIO_RST, FALSE);
    SleepMs(15);
    GpioSetOut(c, GPIO_RST, TRUE);
    SleepMs(120);

    /* Drain initial FIFO events and log EVERY non-zero event */
    UCHAR fifoCmd = 0x86u;
    UCHAR ev[8];
    for (ULONG i = 0; i < 16u; i++) {
        RtlZeroMemory(ev, sizeof(ev));
        NTSTATUS st = FtsXfer(c, &fifoCmd, 1, ev, 8);
        if (!NT_SUCCESS(st)) {
            TouchLog("INIT FIFO[%u]: BUS ERROR %08x\n", i, st);
            break;
        }
        if (ev[0] == 0x00u) break;
        TouchLog("INIT FIFO[%u]: %02x %02x %02x %02x %02x %02x %02x %02x\n",
                 i, ev[0], ev[1], ev[2], ev[3], ev[4], ev[5], ev[6], ev[7]);
    }

    /* Read chip ID */
    const UCHAR idCmd[5] = { 0xFA, 0x20, 0x00, 0x00, 0x00 };
    UCHAR idResp[8] = {0};
    NTSTATUS st = FtsXfer(c, idCmd, 5, idResp, 8);
    TouchLog("CHIP_ID st=%08x data=%02x %02x %02x %02x %02x %02x %02x %02x\n",
             st, idResp[0], idResp[1], idResp[2], idResp[3], idResp[4], idResp[5], idResp[6], idResp[7]);

    /* Read SysInfo (0xA4 0x06 0x01) -> wait echo, then dump 0xA6 */
    const UCHAR sysReq[3] = { 0xA4, 0x06, 0x01 };
    st = FtsXfer(c, sysReq, 3, NULL, 0);
    SleepMs(30);
    for (ULONG i = 0; i < 8u; i++) {
        RtlZeroMemory(ev, sizeof(ev));
        if (NT_SUCCESS(FtsXfer(c, &fifoCmd, 1, ev, 8)) && ev[0] != 0) {
            TouchLog("SYSINFO EV[%u]: %02x %02x %02x %02x %02x %02x %02x %02x\n",
                     i, ev[0], ev[1], ev[2], ev[3], ev[4], ev[5], ev[6], ev[7]);
        } else break;
    }
    const UCHAR sysRead[3] = { 0xA6, 0x00, 0x00 };
    UCHAR si[160] = {0};
    st = FtsXfer(c, sysRead, 3, si, sizeof(si));
    /* Offsets in FTS521 SysInfo: header(16) + api(2)+fw(2)+cfg(2)+afe(2)+... let's dump key chunks */
    USHORT resX = (USHORT)(si[80] | (si[81] << 8));
    USHORT resY = (USHORT)(si[82] | (si[83] << 8));
    USHORT msRawAddr = (USHORT)(si[136] | (si[137] << 8));
    TouchLog("SYSINFO st=%08x hdr=%02x %02x fw=%02x%02x cfg=%02x%02x res=%ux%u tx=%u rx=%u msRaw=0x%04x\n",
             st, si[0], si[1], si[17], si[16], si[19], si[18], resX, resY, si[84], si[85], msRawAddr);
    TouchLog("SYSINFO[76..95]: %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x\n",
             si[76], si[77], si[78], si[79], si[80], si[81], si[82], si[83],
             si[84], si[85], si[86], si[87], si[88], si[89], si[90], si[91]);
    TouchLog("SYSINFO[128..143]: %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x\n",
             si[128], si[129], si[130], si[131], si[132], si[133], si[134], si[135],
             si[136], si[137], si[138], si[139], si[140], si[141], si[142], si[143]);

    /* Send SENSE_ON (0xA0 0x00 0x01) + clear features + SENSE_ON + gesture cmd */
    const UCHAR cmdSenseOn[3] = { 0xA0, 0x00, 0x01 };
    const UCHAR cmdF0[3]      = { 0xA2, 0x00, 0x00 };
    const UCHAR cmdF1[3]      = { 0xA2, 0x01, 0x00 };
    const UCHAR cmdF2[3]      = { 0xA2, 0x02, 0x00 };
    const UCHAR cmdGest[6]    = { 0xA2, 0x03, 0x00, 0x00, 0x00, 0x03 };
    NTSTATUS s1 = FtsXfer(c, cmdSenseOn, 3, NULL, 0); SleepMs(10);
    NTSTATUS s2 = FtsXfer(c, cmdF0, 3, NULL, 0);      SleepMs(5);
    NTSTATUS s3 = FtsXfer(c, cmdF1, 3, NULL, 0);      SleepMs(5);
    NTSTATUS s4 = FtsXfer(c, cmdF2, 3, NULL, 0);      SleepMs(5);
    NTSTATUS s5 = FtsXfer(c, cmdSenseOn, 3, NULL, 0); SleepMs(10);
    NTSTATUS s6 = FtsXfer(c, cmdGest, 6, NULL, 0);    SleepMs(100);
    TouchLog("CMDS: s1=%08x s2=%08x s3=%08x s4=%08x s5=%08x s6=%08x irq=%u\n",
             s1, s2, s3, s4, s5, s6, GpioRead(c, GPIO_IRQ) ? 1u : 0u);

    FtsClearGripZones(c, TRUE);

    /* Read live MS_RAW / MS_FILTER / MS_BASELINE frame samples */
    if (msRawAddr != 0 && msRawAddr != 0xFFFFu) {
        UCHAR rawCmd[3] = { 0xA6, (UCHAR)(msRawAddr >> 8), (UCHAR)(msRawAddr & 0xFF) };
        UCHAR rawBuf[32] = {0};
        NTSTATUS rs = FtsXfer(c, rawCmd, 3, rawBuf, sizeof(rawBuf));
        SHORT *v = (SHORT *)rawBuf;
        TouchLog("MS_RAW(0x%04x) st=%08x: %d %d %d %d %d %d %d %d\n",
                 msRawAddr, rs, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);

        USHORT filtAddr = (USHORT)(si[138] | (si[139] << 8));
        USHORT baseAddr = (USHORT)(si[142] | (si[143] << 8));
        UCHAR fCmd[3] = { 0xA6, (UCHAR)(filtAddr >> 8), (UCHAR)(filtAddr & 0xFF) };
        UCHAR bCmd[3] = { 0xA6, (UCHAR)(baseAddr >> 8), (UCHAR)(baseAddr & 0xFF) };
        UCHAR fBuf[16] = {0}, bBuf[16] = {0};
        FtsXfer(c, fCmd, 3, fBuf, sizeof(fBuf));
        FtsXfer(c, bCmd, 3, bBuf, sizeof(bBuf));
        SHORT *fv = (SHORT *)fBuf, *bv = (SHORT *)bBuf;
        TouchLog("MS_FILT(0x%04x): %d %d %d %d | MS_BASE(0x%04x): %d %d %d %d\n",
                 filtAddr, fv[0], fv[1], fv[2], fv[3], baseAddr, bv[0], bv[1], bv[2], bv[3]);
    }

    /* Safe read-only SPMI observer probe (0x0E600000, stride 0x80) for PM8150B GPIO5 (0x2C4) & PM8150A L1 (0x540) */
    {
        PHYSICAL_ADDRESS paCore, paObs;
        paCore.QuadPart = 0x0C440000LL;
        paObs.QuadPart  = 0x0E600000LL;
        PUCHAR spmiCore = (PUCHAR)MmMapIoSpace(paCore, 0x2000u, MmNonCached);
        PUCHAR spmiObs  = (PUCHAR)MmMapIoSpace(paObs, 0x10000u, MmNonCached);
        if (spmiCore && spmiObs) {
            ULONG ch = READ_REGISTER_ULONG((PULONG)(spmiCore + 4)) & 0x7FFu;
            const USHORT ppids[3] = { 0x2C4u, 0x540u, 0x54Au };
            const char *names[3]  = { "PM8150B_GPIO5(0x2C4)", "PM8150A_L1(0x540)", "PM8150A_L11(0x54A)" };
            for (int k = 0; k < 3; k++) {
                ULONG apid = 0xFFFFu;
                for (ULONG i = 0; i < ch && i < 512u; i++) {
                    ULONG m = READ_REGISTER_ULONG((PULONG)(spmiCore + 0x900u + 4u * i));
                    if (m && (((m >> 8) & 0xFFFu) == ppids[k])) { apid = i; break; }
                }
                if (apid != 0xFFFFu) {
                    PUCHAR slot = spmiObs + 0x80u * apid;
                    UCHAR r[8] = {0};
                    for (UCHAR off = 0; off < 8u; off++) {
                        WRITE_REGISTER_ULONG((PULONG)slot, (1u << 27) | ((ULONG)(0x40u + off) << 4));
                        for (ULONG t = 0; t < 5000u; t++) {
                            if (READ_REGISTER_ULONG((PULONG)(slot + 8)) & 1u) break;
                            KeStallExecutionProcessor(1);
                        }
                        r[off] = (UCHAR)(READ_REGISTER_ULONG((PULONG)(slot + 0x18)) & 0xFFu);
                    }
                    TouchLog("SPMI %s apid=%u: 40=%02x 41=%02x 42=%02x 43=%02x 44=%02x 45=%02x 46=%02x 47=%02x\n",
                             names[k], apid, r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
                } else {
                    TouchLog("SPMI %s: NOT FOUND (ch=%u)\n", names[k], ch);
                }
            }
        }
        if (spmiObs) MmUnmapIoSpace(spmiObs, 0x10000u);
        if (spmiCore) MmUnmapIoSpace(spmiCore, 0x2000u);
    }

    /* Drain any response events after SENSE_ON */
    for (ULONG i = 0; i < 8u; i++) {
        RtlZeroMemory(ev, sizeof(ev));
        if (NT_SUCCESS(FtsXfer(c, &fifoCmd, 1, ev, 8)) && ev[0] != 0) {
            TouchLog("POST_SENSE EV[%u]: %02x %02x %02x %02x %02x %02x %02x %02x\n",
                     i, ev[0], ev[1], ev[2], ev[3], ev[4], ev[5], ev[6], ev[7]);
        } else break;
    }
}

static void PollThread(PVOID ctx)
{
    PTOUCH_CTX c = (PTOUCH_CTX)ctx;
    /* The bus is driven by the CPU, so this thread must get its turn while a game uses all cores (apps run at 8-15).
       At the default priority 8 touch stopped responding in Minecraft. It only needs a fraction of each 8 ms. */
    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY + 4);
    g_I2cDelayUs = 5;
    FtsInitAndLog(c);

    UCHAR fifoCmd = 0x86u;
    UCHAR ev[8];
    LARGE_INTEGER wait8ms;
    wait8ms.QuadPart = -80000LL; /* 8ms = 125Hz */
    ULONGLONG lastEvent = KeQueryInterruptTime();
    ULONG errRun = 0;
    ULONGLONG lastReport = 0, lastRead = 0, rateStart = 0;
    ULONG rateN = 0;
    g_I2cDelayUs = 2;
    /* Stay on the small cores: the bus code waits actively and must not hold up the core that draws the screen. */
    KeSetSystemAffinityThread((KAFFINITY)0x0E);
    /* While a finger is down look at the panel's interrupt line every 2 ms with a precise timer (normal waits are 8-16 ms, uneven). */
    PEX_TIMER fast = ExAllocateTimer(NULL, NULL, EX_TIMER_HIGH_RESOLUTION);

    while (InterlockedCompareExchange(&c->Running, 1, 1)) {
        if (fast && c->ActiveMask != 0) {
            PVOID w[2] = { &c->StopEvent, fast };
            ExSetTimer(fast, -20000LL, 0, NULL);
            if (KeWaitForMultipleObjects(2, w, WaitAny, Executive, KernelMode, FALSE, NULL, NULL) == STATUS_WAIT_0)
                break;
            /* line is low = the panel has something; read every 8 ms anyway in case the line is missed */
            if (GpioRead(c, GPIO_IRQ) && KeQueryInterruptTime() - lastRead < 80000ULL) continue;
        } else if (fast) {
            /* No finger: look at the line every 4 ms, so that a quick swipe is seen while it is still at the edge. Read anyway every 16 ms. */
            PVOID w[2] = { &c->StopEvent, fast };
            ExSetTimer(fast, -40000LL, 0, NULL);
            if (KeWaitForMultipleObjects(2, w, WaitAny, Executive, KernelMode, FALSE, NULL, NULL) == STATUS_WAIT_0)
                break;
            if (GpioRead(c, GPIO_IRQ) && KeQueryInterruptTime() - lastRead < 160000ULL) continue;
        } else if (KeWaitForSingleObject(&c->StopEvent, Executive, KernelMode, FALSE, &wait8ms) == STATUS_SUCCESS)
            break;
        lastRead = KeQueryInterruptTime();

        c->Polls++;
        ULONG liftedMask = 0;
        BOOLEAN dirty = FALSE;
        for (ULONG burst = 0; burst < 32u; burst++) {
            RtlZeroMemory(ev, sizeof(ev));
            NTSTATUS st = FtsXfer(c, &fifoCmd, 1, ev, 8);
            if (!NT_SUCCESS(st)) {
                c->BusErrors++;
                c->Suspect = 1;
                I2cBusRecover(c);
                if (++errRun == 3u && g_I2cDelayUs == 2u) { g_I2cDelayUs = 5; TouchLog("bus errors: back to the slow bus speed\n"); }
                break;
            }
            errRun = 0;
            if (ev[0] == 0x00u) break;
            if (ev[0] == 0xF3u) { c->Suspect = 1; if (c->LogEvents < 400u) { c->LogEvents++; TouchLog("PANEL ERROR %02x %02x %02x %02x\n", ev[1], ev[2], ev[3], ev[4]); } }

            c->Events++;
            lastEvent = KeQueryInterruptTime();
            if (c->LogEvents < 40u) {
                c->LogEvents++;
                TouchLog("EV[%u] p=%u irq=%u: %02x %02x %02x %02x %02x %02x %02x %02x\n",
                         c->LogEvents, c->Polls, GpioRead(c, GPIO_IRQ) ? 1u : 0u,
                         ev[0], ev[1], ev[2], ev[3], ev[4], ev[5], ev[6], ev[7]);
            }

            /* Controller Ready / ESD Reset (0x03 / 0x10): release all contacts and re-enable sense */
            if (ev[0] == 0x03u || ev[0] == 0x10u) {
                if (c->ActiveMask) {
                    liftedMask |= c->ActiveMask;
                    c->ActiveMask = 0;
                    dirty = TRUE;
                }
                const UCHAR cmdSenseOn[3] = { 0xA0, 0x00, 0x01 };
                FtsXfer(c, cmdSenseOn, 3, NULL, 0);
                FtsClearGripZones(c, FALSE);
                continue;
            }

            UCHAR id = (ev[1] >> 4) & 0x0Fu;
            if (id < MAX_CONTACTS) {
                if (ev[0] == 0x13u || ev[0] == 0x23u) {
                    BOOLEAN first = (c->ActiveMask & (1u << id)) == 0;
                    USHORT x = (USHORT)(ev[2] | ((ev[3] & 0x0Fu) << 8));
                    USHORT y = (USHORT)((ev[3] >> 4) | (ev[4] << 4));
                    if (x > MAX_X) x = MAX_X; /* a touch on the very edge: keep it */
                    if (y > MAX_Y) y = MAX_Y;
                    {
                        c->SlotX[id] = x;
                        c->SlotY[id] = y;
                        c->ActiveMask |= (1u << id);
                        liftedMask &= ~(1u << id);
                        dirty = TRUE;
                        if (first && c->DownLogs < 300u) { c->DownLogs++; TouchLog("DOWN id=%u x=%u y=%u\n", id, x, y); }
                    }
                } else if (ev[0] == 0x33u) {
                    c->ActiveMask &= ~(1u << id);
                    liftedMask |= (1u << id);
                    dirty = TRUE;
                }
            }
            if ((ev[7] & 0x1Fu) == 0) break;
        }

        /* The panel is silent while a finger is held still, so silence alone must NOT release it (it used to after 180 polls, which cancelled holds).
           Release only if an event may have been lost and nothing came for 1.5 s, or as a last resort after 60 s of silence. */
        if (!dirty && c->ActiveMask != 0 && GpioRead(c, GPIO_IRQ)) {
            ULONGLONG quiet = KeQueryInterruptTime() - lastEvent;
            if ((c->Suspect && quiet > 15000000ULL) || quiet > 600000000ULL) {
                TouchLog("RELEASE mask=%x quiet=%u ms suspect=%u\n", c->ActiveMask, (ULONG)(quiet / 10000ULL), c->Suspect);
                liftedMask = c->ActiveMask;
                c->ActiveMask = 0;
                dirty = TRUE;
            }
        }
        if (c->ActiveMask == 0) c->Suspect = 0;

        /* A finger that is held still: tell Windows now and then that it is still down. Not more often: repeating
           old positions while the finger moves makes scrolling stutter. */
        if (!dirty && c->ActiveMask != 0 && KeQueryInterruptTime() - lastReport > 500000ULL) dirty = TRUE;
        if (dirty) lastReport = KeQueryInterruptTime();

        /* Emit atomic Windows 11 HID Multi-Touch Hybrid Mode frame */
        if (dirty) {
            ULONG frameMask = c->ActiveMask | liftedMask;
            UCHAR total = 0;
            for (ULONG id = 0; id < MAX_CONTACTS; id++) {
                if (frameMask & (1u << id)) total++;
            }
            if (total > 0) {
                USHORT scanTime = (USHORT)((KeQueryInterruptTime() / 1000ULL) & 0xFFFFu);
                UCHAR emitted = 0;
                for (ULONG id = 0; id < MAX_CONTACTS; id++) {
                    if (frameMask & (1u << id)) {
                        BOOLEAN down = (c->ActiveMask & (1u << id)) != 0;
                        FtsSubmitReport(c, (UCHAR)id, down, c->SlotX[id], c->SlotY[id],
                                        scanTime, (emitted == 0u) ? total : 0u);
                        emitted++;
                    }
                }
            }
        }

        /* reports per second while dragging, for checking smoothness */
        if (dirty) {
            ULONGLONG now = KeQueryInterruptTime();
            if (now - rateStart > 20000000ULL) { rateStart = now; rateN = 0; }
            else if (++rateN && now - rateStart > 10000000ULL) { TouchLog("RATE %u frames/s\n", (ULONG)(rateN * 10000000ULL / (now - rateStart))); rateStart = now; rateN = 0; }
        }
        if ((c->Polls % 625u) == 0u) {
            TouchLog("STAT polls=%u events=%u reports=%u busErr=%u irq=%u\n",
                     c->Polls, c->Events, c->Reports, c->BusErrors, GpioRead(c, GPIO_IRQ) ? 1u : 0u);
        }
    }
    if (fast) ExDeleteTimer(fast, TRUE, FALSE, NULL);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static NTSTATUS EvtPrepareHardware(WDFDEVICE dev, WDFCMRESLIST raw, WDFCMRESLIST trans)
{
    UNREFERENCED_PARAMETER(raw);
    PTOUCH_CTX c = GetTouchCtx(dev);
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = 0x0F500000LL;
    ULONG len = 0x80000u;

    ULONG cnt = WdfCmResourceListGetCount(trans);
    for (ULONG i = 0; i < cnt; i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR d = WdfCmResourceListGetDescriptor(trans, i);
        if (d && d->Type == CmResourceTypeMemory) {
            pa = d->u.Memory.Start;
            len = d->u.Memory.Length;
            break;
        }
    }
    c->Tlmm = (PUCHAR)MmMapIoSpace(pa, len, MmNonCached);
    if (!c->Tlmm) return STATUS_INSUFFICIENT_RESOURCES;
    c->TlmmSize = len;

    VHF_CONFIG cfg;
    VHF_CONFIG_INIT(&cfg, WdfDeviceWdmGetDeviceObject(dev),
                    sizeof(g_HidReportDesc), (PUCHAR)g_HidReportDesc);
    cfg.VendorID  = 0x0483;
    cfg.ProductID = 0x5210;
    cfg.VersionNumber = 0x0001;
    cfg.VhfClientContext = c;
    cfg.EvtVhfAsyncOperationGetFeature = EvtVhfGetFeature;
    NTSTATUS st = VhfCreate(&cfg, &c->Vhf);
    if (NT_SUCCESS(st)) {
        st = VhfStart(c->Vhf);
    }
    TouchLog("PrepareHardware tlmm=%p len=%x vhf=%p st=%08x\n", c->Tlmm, len, c->Vhf, st);
    return STATUS_SUCCESS;
}

static NTSTATUS EvtReleaseHardware(WDFDEVICE dev, WDFCMRESLIST trans)
{
    UNREFERENCED_PARAMETER(trans);
    PTOUCH_CTX c = GetTouchCtx(dev);
    if (c->Vhf) {
        VhfDelete(c->Vhf, TRUE);
        c->Vhf = NULL;
    }
    if (c->Tlmm) {
        MmUnmapIoSpace(c->Tlmm, c->TlmmSize);
        c->Tlmm = NULL;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS EvtD0Entry(WDFDEVICE dev, WDF_POWER_DEVICE_STATE prev)
{
    UNREFERENCED_PARAMETER(prev);
    PTOUCH_CTX c = GetTouchCtx(dev);
    KeInitializeEvent(&c->StopEvent, NotificationEvent, FALSE);
    InterlockedExchange(&c->Running, 1);
    HANDLE hThread = NULL;
    NTSTATUS st = PsCreateSystemThread(&hThread, THREAD_ALL_ACCESS, NULL, NULL, NULL, PollThread, c);
    if (NT_SUCCESS(st) && hThread) {
        ObReferenceObjectByHandle(hThread, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&c->Thread, NULL);
        ZwClose(hThread);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS EvtD0Exit(WDFDEVICE dev, WDF_POWER_DEVICE_STATE target)
{
    UNREFERENCED_PARAMETER(target);
    PTOUCH_CTX c = GetTouchCtx(dev);
    InterlockedExchange(&c->Running, 0);
    KeSetEvent(&c->StopEvent, 0, FALSE);
    if (c->Thread) {
        KeWaitForSingleObject(c->Thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(c->Thread);
        c->Thread = NULL;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS EvtDeviceAdd(WDFDRIVER drv, PWDFDEVICE_INIT init)
{
    UNREFERENCED_PARAMETER(drv);
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = EvtPrepareHardware;
    pnp.EvtDeviceReleaseHardware = EvtReleaseHardware;
    pnp.EvtDeviceD0Entry         = EvtD0Entry;
    pnp.EvtDeviceD0Exit          = EvtD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(init, &pnp);

    WDF_OBJECT_ATTRIBUTES attr;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, TOUCH_CTX);
    WDFDEVICE dev;
    NTSTATUS st = WdfDeviceCreate(&init, &attr, &dev);
    if (NT_SUCCESS(st)) {
        PTOUCH_CTX c = GetTouchCtx(dev);
        RtlZeroMemory(c, sizeof(*c));
        c->Device = dev;
    }
    return st;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT drvObj, PUNICODE_STRING regPath)
{
    WDF_DRIVER_CONFIG cfg;
    WDF_DRIVER_CONFIG_INIT(&cfg, EvtDeviceAdd);
    return WdfDriverCreate(drvObj, regPath, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}
