/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Xiaomi Mi 10 (umi) touchscreen: ST FTS521 (KMDF 1.31 + VHF)
 *   I2C address 0x49, interrupt (level, active low), reset and AVDD pins: all from the ACPI _CRS of ACPI\UMI0003, used
 * through Windows' own controllers (qci2c, qcgpio). No register access in this driver. Log:
 * C:\Windows\Temp\fts521.log
 */
#include <ntddk.h>
#include <wdf.h>
#include <vhf.h>
#include <ntstrsafe.h>
#include "../umi_spb.h"

#define PIN_RESET    0u /* order of the GpioIo entries in _CRS */
#define PIN_AVDD     1u
#define MAX_CONTACTS 10u
#define MAX_X        1079u
#define MAX_Y        2339u
#define FTS_EVENT    8u /* bytes per event */

/* Standard Windows 11 10-finger HID Touch Screen Descriptor (Report ID 1 Input, Report ID 2 Feature) */
static const UCHAR g_HidReportDesc[] = {
    0x05, 0x0D,                   /* Usage Page (Digitizer) */
    0x09, 0x04,                   /* Usage (Touch Screen) */
    0xA1, 0x01,                   /* Collection (Application) */
    0x85, 0x01,                   /*   Report ID (1) */
    0x09, 0x22,                   /*   Usage (Finger) */
    0xA1, 0x02,                   /*   Collection (Logical) */
    0x09, 0x42,                   /*     Usage (Tip Switch) */
    0x09, 0x32,                   /*     Usage (In Range) */
    0x15, 0x00,                   /*     Logical Minimum (0) */
    0x25, 0x01,                   /*     Logical Maximum (1) */
    0x75, 0x01,                   /*     Report Size (1) */
    0x95, 0x02,                   /*     Report Count (2) */
    0x81, 0x02,                   /*     Input (Data,Var,Abs) */
    0x95, 0x06,                   /*     Report Count (6) padding */
    0x81, 0x03,                   /*     Input (Const,Var,Abs) */
    0x75, 0x08,                   /*     Report Size (8) */
    0x09, 0x51,                   /*     Usage (Contact Identifier) */
    0x95, 0x01,                   /*     Report Count (1) */
    0x25, 0x0A,                   /*     Logical Maximum (10) */
    0x81, 0x02,                   /*     Input (Data,Var,Abs) */
    0x05, 0x01,                   /*     Usage Page (Generic Desktop) */
    0x26, 0x37, 0x04,             /*     Logical Maximum (1079) */
    0x75, 0x10,                   /*     Report Size (16) */
    0x55, 0x00,                   /*     Unit Exponent (0) */
    0x65, 0x00,                   /*     Unit (None) */
    0x09, 0x30,                   /*     Usage (X) */
    0x35, 0x00,                   /*     Physical Minimum (0) */
    0x46, 0x37, 0x04,             /*     Physical Maximum (1079) */
    0x95, 0x01,                   /*     Report Count (1) */
    0x81, 0x02,                   /*     Input (Data,Var,Abs) */
    0x26, 0x23, 0x09,             /*     Logical Maximum (2339) */
    0x46, 0x23, 0x09,             /*     Physical Maximum (2339) */
    0x09, 0x31,                   /*     Usage (Y) */
    0x81, 0x02,                   /*     Input (Data,Var,Abs) */
    0xC0,                         /*   End Collection */
    0x05, 0x0D,                   /*   Usage Page (Digitizer) */
    0x55, 0x0C,                   /*   Unit Exponent (-4 -> 100us) */
    0x66, 0x01, 0x10,             /*   Unit (Seconds) */
    0x47, 0xFF, 0xFF, 0x00, 0x00, /*   Physical Maximum (65535) */
    0x27, 0xFF, 0xFF, 0x00, 0x00, /*   Logical Maximum (65535) */
    0x75, 0x10,                   /*   Report Size (16) */
    0x95, 0x01,                   /*   Report Count (1) */
    0x09, 0x56,                   /*   Usage (Scan Time) */
    0x81, 0x02,                   /*   Input (Data,Var,Abs) */
    0x09, 0x54,                   /*   Usage (Contact Count) */
    0x95, 0x01,                   /*   Report Count (1) */
    0x75, 0x08,                   /*   Report Size (8) */
    0x15, 0x00,                   /*   Logical Minimum (0) */
    0x25, 0x0A,                   /*   Logical Maximum (10) */
    0x81, 0x02,                   /*   Input (Data,Var,Abs) */
    0x85, 0x02,                   /*   Report ID (2) */
    0x09, 0x55,                   /*   Usage (Contact Count Maximum) */
    0x75, 0x08,                   /*   Report Size (8) */
    0x95, 0x01,                   /*   Report Count (1) */
    0x25, 0x0A,                   /*   Logical Maximum (10) */
    0xB1, 0x02,                   /*   Feature (Data,Var,Abs) */
    0xC0                          /* End Collection */
};

#pragma pack(push, 1)

typedef struct _TOUCH_HID_REPORT {
    UCHAR ReportId;     /* 1 */
    UCHAR TipSwitch;    /* bit 0 = TipSwitch, bit 1 = InRange */
    UCHAR ContactId;    /* 0..9 */
    USHORT X;           /* 0..1079 */
    USHORT Y;           /* 0..2339 */
    USHORT ScanTime;    /* 100us units */
    UCHAR ContactCount; /* 1 */
} TOUCH_HID_REPORT;

#pragma pack(pop)

typedef struct _TOUCH_CTX {
    WDFDEVICE Device;
    VHFHANDLE Vhf;
    UMI_SPB Spb;
    WDFINTERRUPT Interrupt;
    WDFWAITLOCK Lock; /* contacts and reports: interrupt and timer */
    WDFTIMER Timer;   /* runs while a finger is down */
    ULONG Irqs, Events, Reports, BusErrors, ErrRun, LogEvents, DownLogs;
    USHORT SlotX[MAX_CONTACTS], SlotY[MAX_CONTACTS];
    ULONG ActiveMask;
    ULONG Suspect; /* an event may have been lost: a finger could be stuck */
    ULONGLONG LastEvent, LastReport, RateStart;
    BOOLEAN Pending;  /* a position was held back, the timer sends it */
    ULONG RateN;
} TOUCH_CTX, *PTOUCH_CTX;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(TOUCH_CTX, GetTouchCtx)

static void TouchLog(const char *fmt, ...)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return;
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    NTSTATUS st = RtlStringCbVPrintfA(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (!NT_SUCCESS(st))
        return;

    size_t len = 0;
    RtlStringCbLengthA(buf, sizeof(buf), &len);
    if (!len)
        return;

    UNICODE_STRING path;
    RtlInitUnicodeString(&path, L"\\??\\C:\\Windows\\Temp\\fts521.log");
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    HANDLE h = NULL;
    IO_STATUS_BLOCK iosb;
    st = ZwCreateFile(&h, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                      FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN_IF, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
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

/* write, or write + read in one transaction */
static NTSTATUS FtsXfer(PTOUCH_CTX c, const UCHAR *tx, ULONG txLen, UCHAR *rx, ULONG rxLen)
{
    return rxLen ? SpbWriteRead(&c->Spb, tx, txLen, rx, rxLen) : SpbWrite(&c->Spb, tx, txLen);
}

static VOID EvtVhfGetFeature(PVOID VhfClientContext, VHFOPERATIONHANDLE VhfOperationHandle, PVOID VhfOperationContext,
                             PHID_XFER_PACKET HidTransferPacket)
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

static void FtsSubmitReport(PTOUCH_CTX c, UCHAR id, BOOLEAN down, USHORT x, USHORT y, USHORT scanTime,
                            UCHAR contactCount)
{
    if (!c->Vhf)
        return;
    TOUCH_HID_REPORT rpt;
    RtlZeroMemory(&rpt, sizeof(rpt));
    rpt.ReportId = 1;
    rpt.TipSwitch = down ? 0x03u : 0x00u; /* TipSwitch | InRange */
    rpt.ContactId = id;
    rpt.X = x;
    rpt.Y = y;
    rpt.ScanTime = scanTime;
    rpt.ContactCount = contactCount;

    HID_XFER_PACKET pkt;
    pkt.reportBuffer = (PUCHAR)&rpt;
    pkt.reportBufferLen = sizeof(rpt);
    pkt.reportId = 1;
    NTSTATUS st = VhfReadReportSubmit(c->Vhf, &pkt);
    if (NT_SUCCESS(st))
        c->Reports++;
}

/* The panel firmware ignores or delays touches in "grip" zones: type 0 = corners, 1 = edges, 2 = dead zone, each with 4
   rectangles (Xiaomi's fts.c: fts_set_grip_rect, command C0 0C; C1 12 reads one back). Android sets them for its own
   gestures. Windows needs the edges (swipe from the edge, taskbar, corners), so all of them are set to an empty
   rectangle. Kept in RAM only, so repeat after a panel reset. */
static void FtsClearGripZones(PTOUCH_CTX c, BOOLEAN log)
{
    const UCHAR mode[4] = {0xC0, 0x08, 0x00, 0x00}; /* no game mode, direction 0 */
    NTSTATUS st = FtsXfer(c, mode, 4, NULL, 0);
    SleepMs(20);
    if (log)
        TouchLog("GRIP mode st=%08x\n", st);
    for (UCHAR type = 0; type < 3u; type++) {
        for (UCHAR pos = 0; pos < 4u; pos++) {
            const UCHAR get[4] = {0xC1, 0x12, type, pos};
            UCHAR set[12] = {0xC0, 0x0C, type, pos}, a[8] = {0}, b[8] = {0};
            NTSTATUS s1 = FtsXfer(c, get, 4, a, 8), s2 = STATUS_SUCCESS;
            ULONG tries = 0, left = 0;
            for (ULONG i = 0; i < 8u; i++)
                left |= a[i];
            /* the panel drops a command that comes too soon after the previous one: check it and repeat */
            while (left && tries < 8u) {
                tries++;
                s2 = FtsXfer(c, set, 12, NULL, 0);
                SleepMs(20);
                if (!NT_SUCCESS(FtsXfer(c, get, 4, b, 8)))
                    continue;
                left = 0;
                for (ULONG i = 0; i < 8u; i++)
                    left |= b[i];
            }
            if (log || left)
                TouchLog(
                    "GRIP type=%u pos=%u st=%08x/%08x before %02x %02x %02x %02x %02x %02x %02x %02x tries=%u %s\n",
                    type, pos, s1, s2, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], tries,
                    left ? "STILL ON" : "off");
        }
    }
}

/* Starts the panel. The interrupt is not connected yet. */
static NTSTATUS FtsStart(PTOUCH_CTX c)
{
    const UCHAR fifo = 0x86u, idCmd[5] = {0xFA, 0x20, 0x00, 0x00, 0x00};
    const UCHAR senseOn[3] = {0xA0, 0x00, 0x01}, f0[3] = {0xA2, 0x00, 0x00}, f1[3] = {0xA2, 0x01, 0x00},
                f2[3] = {0xA2, 0x02, 0x00};
    const UCHAR gesture[6] = {0xA2, 0x03, 0x00, 0x00, 0x00, 0x03};
    UCHAR ev[FTS_EVENT], id[8] = {0};
    NTSTATUS a = SpbPinSet(&c->Spb, PIN_AVDD, TRUE);
    SleepMs(15);
    NTSTATUS r1 = SpbPinSet(&c->Spb, PIN_RESET, FALSE);
    SleepMs(15);
    NTSTATUS r2 = SpbPinSet(&c->Spb, PIN_RESET, TRUE);
    SleepMs(120);
    for (ULONG i = 0; i < 16u; i++) {
        RtlZeroMemory(ev, sizeof(ev));
        if (!NT_SUCCESS(FtsXfer(c, &fifo, 1, ev, sizeof(ev))) || !ev[0])
            break;
        TouchLog("start event %02x %02x %02x %02x\n", ev[0], ev[1], ev[2], ev[3]);
    }
    NTSTATUS st = FtsXfer(c, idCmd, sizeof(idCmd), id, sizeof(id));
    TouchLog("pins avdd=%08x reset=%08x/%08x chip id st=%08x %02x %02x %02x %02x\n", a, r1, r2, st, id[0], id[1], id[2],
             id[3]);
    if (!NT_SUCCESS(st))
        return st;
    NTSTATUS s1 = FtsXfer(c, senseOn, 3, NULL, 0);
    SleepMs(10);
    NTSTATUS s2 = FtsXfer(c, f0, 3, NULL, 0);
    SleepMs(5);
    NTSTATUS s3 = FtsXfer(c, f1, 3, NULL, 0);
    SleepMs(5);
    NTSTATUS s4 = FtsXfer(c, f2, 3, NULL, 0);
    SleepMs(5);
    NTSTATUS s5 = FtsXfer(c, senseOn, 3, NULL, 0);
    SleepMs(10);
    NTSTATUS s6 = FtsXfer(c, gesture, 6, NULL, 0);
    SleepMs(100);
    TouchLog("commands %08x %08x %08x %08x %08x %08x\n", s1, s2, s3, s4, s5, s6);
    FtsClearGripZones(c, TRUE);
    return STATUS_SUCCESS;
}

/* The panel measures about 175 times a second. Windows handles every report of a finger that resizes a window one by one
 * and falls seconds behind, so moves are sent at about the rate of the 90 Hz display (every second one). */
#define MOVE_INTERVAL 95000ULL /* 100 ns units */

/* Sends one frame with all fingers that are down or were lifted. Lock held. */
static void SendFrame(PTOUCH_CTX c, ULONG lifted)
{
    ULONG mask = c->ActiveMask | lifted, first = 1;
    ULONGLONG now = KeQueryInterruptTime();
    UCHAR total = 0;
    USHORT scan = (USHORT)((now / 1000ULL) & 0xFFFFu);
    for (ULONG id = 0; id < MAX_CONTACTS; id++)
        if (mask & (1u << id))
            total++;
    if (!total)
        return;
    for (ULONG id = 0; id < MAX_CONTACTS; id++) {
        if (!(mask & (1u << id)))
            continue;
        FtsSubmitReport(c, (UCHAR)id, (c->ActiveMask & (1u << id)) != 0, c->SlotX[id], c->SlotY[id], scan,
                        first ? total : 0u);
        first = 0;
    }
    c->LastReport = now;
    if (now - c->RateStart > 20000000ULL) {
        c->RateStart = now;
        c->RateN = 0;
    } else if (++c->RateN && now - c->RateStart > 10000000ULL) {
        TouchLog("RATE %u frames/s\n", (ULONG)(c->RateN * 10000000ULL / (now - c->RateStart)));
        c->RateStart = now;
        c->RateN = 0;
    }
}

/* Takes one event over. Returns the fingers it lifted; *dirty = something changed. Lock held. */
static ULONG TakeEvent(PTOUCH_CTX c, const UCHAR *ev, BOOLEAN *dirty)
{
    ULONG lifted = 0;
    c->Events++;
    if (c->LogEvents < 40u) {
        c->LogEvents++;
        TouchLog("EV %02x %02x %02x %02x %02x %02x %02x %02x\n", ev[0], ev[1], ev[2], ev[3], ev[4], ev[5], ev[6],
                 ev[7]);
    }
    if (ev[0] == 0xF3u) {
        c->Suspect = 1;
        if (c->LogEvents < 400u) {
            c->LogEvents++;
            TouchLog("PANEL ERROR %02x %02x %02x %02x\n", ev[1], ev[2], ev[3], ev[4]);
        }
        return 0;
    }
    if (ev[0] == 0x03u ||
        ev[0] == 0x10u) { /* controller ready after a reset: all fingers are gone, switch sensing on again */
        const UCHAR senseOn[3] = {0xA0, 0x00, 0x01};
        lifted = c->ActiveMask;
        c->ActiveMask = 0;
        if (lifted)
            *dirty = TRUE;
        FtsXfer(c, senseOn, 3, NULL, 0);
        FtsClearGripZones(c, FALSE);
        return lifted;
    }
    UCHAR id = (ev[1] >> 4) & 0x0Fu;
    if (id >= MAX_CONTACTS)
        return 0;
    /* low nibble of byte 1 = touch type (1 finger, 2 glove, 4 palm ...). 0 = invalid, which Android's driver drops: the
       panel sends such events from the top left corner while the fingerprint area is pressed, under the ID of the real
       finger. */
    if (!(ev[1] & 0x0Fu) && (ev[0] == 0x13u || ev[0] == 0x23u ||
                             (ev[0] == 0x33u && ev[2] < 40u && !(ev[3]) && !(ev[4]))))
        return 0;
    if (ev[0] == 0x13u || ev[0] == 0x23u) {
        BOOLEAN down = (c->ActiveMask & (1u << id)) == 0;
        USHORT x = (USHORT)(ev[2] | ((ev[3] & 0x0Fu) << 8)), y = (USHORT)((ev[3] >> 4) | (ev[4] << 4));
        c->SlotX[id] = x > MAX_X ? MAX_X : x; /* a touch on the very edge: keep it */
        c->SlotY[id] = y > MAX_Y ? MAX_Y : y;
        c->ActiveMask |= 1u << id;
        *dirty = TRUE;
        if (down && c->DownLogs < 300u) {
            c->DownLogs++;
            TouchLog("DOWN id=%u x=%u y=%u\n", id, c->SlotX[id], c->SlotY[id]);
        }
    } else if (ev[0] == 0x33u) {
        c->ActiveMask &= ~(1u << id);
        lifted = 1u << id;
        *dirty = TRUE;
    }
    return lifted;
}

/* Reads everything the panel has (the line stays low until then). Lock held. */
static NTSTATUS Drain(PTOUCH_CTX c)
{
    const UCHAR fifo = 0x86u;
    UCHAR ev[FTS_EVENT * 16];
    ULONG lifted = 0, before = c->ActiveMask;
    BOOLEAN dirty = FALSE;
    NTSTATUS st = STATUS_SUCCESS;
    for (ULONG round = 0; round < 8u; round++) {
        RtlZeroMemory(ev, FTS_EVENT);
        st = FtsXfer(c, &fifo, 1, ev, FTS_EVENT);
        if (!NT_SUCCESS(st))
            break;
        if (!ev[0])
            break;
        c->LastEvent = KeQueryInterruptTime();
        ULONG l = TakeEvent(c, ev, &dirty), left = ev[7] & 0x1Fu;
        lifted = (lifted | l) & ~c->ActiveMask;
        if (!left)
            break;
        if (left > 16u)
            left = 16u;
        RtlZeroMemory(ev, sizeof(ev));
        st = FtsXfer(c, &fifo, 1, ev, left * FTS_EVENT);
        if (!NT_SUCCESS(st))
            break;
        for (ULONG i = 0; i < left && ev[i * FTS_EVENT]; i++) {
            l = TakeEvent(c, &ev[i * FTS_EVENT], &dirty);
            lifted = (lifted | l) & ~c->ActiveMask;
        }
        if (!(ev[(left - 1u) * FTS_EVENT + 7u] & 0x1Fu))
            break;
    }
    if (!NT_SUCCESS(st)) {
        c->BusErrors++;
        c->Suspect = 1;
        if (c->BusErrors < 20u || !(c->BusErrors % 500u))
            TouchLog("bus error %08x (%u)\n", st, c->BusErrors);
    }
    if (dirty) {
        c->Pending = !lifted && c->ActiveMask == before && KeQueryInterruptTime() - c->LastReport < MOVE_INTERVAL;
        if (!c->Pending)
            SendFrame(c, lifted);
    }
    if (c->ActiveMask)
        WdfTimerStart(c->Timer, WDF_REL_TIMEOUT_IN_MS(c->Pending ? 10 : 50));
    else
        c->Suspect = 0;
    return st;
}

/* Called at PASSIVE_LEVEL because the line belongs to a GPIO controller; reading over I2C is allowed here. */
static BOOLEAN EvtInterruptIsr(WDFINTERRUPT Interrupt, ULONG MessageID)
{
    PTOUCH_CTX c = GetTouchCtx(WdfInterruptGetDevice(Interrupt));
    UNREFERENCED_PARAMETER(MessageID);
    WdfWaitLockAcquire(c->Lock, NULL);
    c->Irqs++;
    NTSTATUS st = Drain(c);
    ULONG run = NT_SUCCESS(st) ? (c->ErrRun = 0) : ++c->ErrRun;
    if (!(c->Irqs % 2000u))
        TouchLog("STAT irqs=%u events=%u reports=%u busErr=%u\n", c->Irqs, c->Events, c->Reports, c->BusErrors);
    WdfWaitLockRelease(c->Lock);
    if (run)
        SleepMs(run > 20u ? 200u : 5u); /* the line stays low when the bus fails: do not spin */
    return TRUE;
}

/* A finger that is held still sends nothing: tell Windows now and then that it is still down. A finger can only be
 * stuck when an event was lost. */
static VOID EvtTimer(WDFTIMER Timer)
{
    PTOUCH_CTX c = GetTouchCtx((WDFDEVICE)WdfTimerGetParentObject(Timer));
    WdfWaitLockAcquire(c->Lock, NULL);
    if (c->ActiveMask) {
        ULONGLONG now = KeQueryInterruptTime(), quiet = now - c->LastEvent;
        if ((c->Suspect && quiet > 15000000ULL) || quiet > 600000000ULL) {
            ULONG lifted = c->ActiveMask;
            TouchLog("RELEASE mask=%x quiet=%u ms suspect=%u\n", lifted, (ULONG)(quiet / 10000ULL), c->Suspect);
            c->ActiveMask = 0;
            c->Suspect = 0;
            SendFrame(c, lifted);
        } else if (c->Pending || now - c->LastReport > 450000ULL)
            SendFrame(c, 0);
        c->Pending = FALSE;
    }
    if (c->ActiveMask)
        WdfTimerStart(Timer, WDF_REL_TIMEOUT_IN_MS(50));
    WdfWaitLockRelease(c->Lock);
}

static NTSTATUS EvtPrepareHardware(WDFDEVICE dev, WDFCMRESLIST raw, WDFCMRESLIST trans)
{
    PTOUCH_CTX c = GetTouchCtx(dev);
    UNREFERENCED_PARAMETER(raw);
    NTSTATUS st = SpbFind(&c->Spb, trans), i2c = st, rst = st, avd = st;
    if (NT_SUCCESS(st)) {
        i2c = SpbOpenOne(dev, c->Spb.I2cId, GENERIC_READ | GENERIC_WRITE, &c->Spb.I2c);
        rst = c->Spb.PinN > PIN_RESET ? SpbOpenOne(dev, c->Spb.PinId[PIN_RESET], GENERIC_WRITE, &c->Spb.Pin[PIN_RESET])
                                      : STATUS_NOT_FOUND;
        avd = c->Spb.PinN > PIN_AVDD ? SpbOpenOne(dev, c->Spb.PinId[PIN_AVDD], GENERIC_WRITE, &c->Spb.Pin[PIN_AVDD])
                                     : STATUS_NOT_FOUND;
    }
    TouchLog("=== fts521 1.0 (qci2c, qcgpio) i2c=%08x reset=%08x avdd=%08x ===\n", i2c, rst, avd);
    if (!NT_SUCCESS(i2c))
        return i2c;

    VHF_CONFIG cfg;
    VHF_CONFIG_INIT(&cfg, WdfDeviceWdmGetDeviceObject(dev), sizeof(g_HidReportDesc), (PUCHAR)g_HidReportDesc);
    cfg.VendorID = 0x0483;
    cfg.ProductID = 0x5210;
    cfg.VersionNumber = 0x0001;
    cfg.VhfClientContext = c;
    cfg.EvtVhfAsyncOperationGetFeature = EvtVhfGetFeature;
    st = VhfCreate(&cfg, &c->Vhf);
    if (NT_SUCCESS(st))
        st = VhfStart(c->Vhf);
    TouchLog("virtual HID device %08x\n", st);
    return st;
}

static NTSTATUS EvtReleaseHardware(WDFDEVICE dev, WDFCMRESLIST trans)
{
    PTOUCH_CTX c = GetTouchCtx(dev);
    UNREFERENCED_PARAMETER(trans);
    WdfTimerStop(c->Timer, TRUE);
    if (c->Vhf) {
        VhfDelete(c->Vhf, TRUE);
        c->Vhf = NULL;
    }
    SpbClose(&c->Spb);
    return STATUS_SUCCESS;
}

/* The interrupt is connected after this returns, so the panel can be started without it. A failure here must not stop
 * the device: it is only logged. */
static NTSTATUS EvtD0Entry(WDFDEVICE dev, WDF_POWER_DEVICE_STATE prev)
{
    PTOUCH_CTX c = GetTouchCtx(dev);
    UNREFERENCED_PARAMETER(prev);
    c->ActiveMask = c->Suspect = c->ErrRun = 0;
    NTSTATUS st = FtsStart(c);
    if (!NT_SUCCESS(st)) {
        TouchLog("panel start failed %08x, second try\n", st);
        SleepMs(100);
        st = FtsStart(c);
    }
    return st;
}

static NTSTATUS EvtD0Exit(WDFDEVICE dev, WDF_POWER_DEVICE_STATE target)
{
    PTOUCH_CTX c = GetTouchCtx(dev);
    UNREFERENCED_PARAMETER(target);
    WdfTimerStop(c->Timer, TRUE);
    WdfWaitLockAcquire(c->Lock, NULL);
    ULONG lifted = c->ActiveMask;
    c->ActiveMask = 0;
    if (lifted)
        SendFrame(c, lifted);
    WdfWaitLockRelease(c->Lock);
    return STATUS_SUCCESS;
}

static NTSTATUS EvtDeviceAdd(WDFDRIVER drv, PWDFDEVICE_INIT init)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES attr;
    WDF_INTERRUPT_CONFIG ic;
    WDF_TIMER_CONFIG tc;
    WDFDEVICE dev;
    UNREFERENCED_PARAMETER(drv);
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = EvtPrepareHardware;
    pnp.EvtDeviceReleaseHardware = EvtReleaseHardware;
    pnp.EvtDeviceD0Entry = EvtD0Entry;
    pnp.EvtDeviceD0Exit = EvtD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(init, &pnp);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, TOUCH_CTX);
    NTSTATUS st = WdfDeviceCreate(&init, &attr, &dev);
    if (!NT_SUCCESS(st))
        return st;
    PTOUCH_CTX c = GetTouchCtx(dev);
    RtlZeroMemory(c, sizeof(*c));
    c->Device = dev;
    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = dev;
    st = WdfWaitLockCreate(&attr, &c->Lock);
    if (!NT_SUCCESS(st))
        return st;
    WDF_TIMER_CONFIG_INIT(&tc, EvtTimer);
    tc.AutomaticSerialization = FALSE;
    attr.ExecutionLevel = WdfExecutionLevelPassive;
    st = WdfTimerCreate(&tc, &attr, &c->Timer);
    if (!NT_SUCCESS(st))
        return st;
    WDF_INTERRUPT_CONFIG_INIT(&ic, EvtInterruptIsr, NULL);
    ic.PassiveHandling = TRUE;
    return WdfInterruptCreate(dev, &ic, WDF_NO_OBJECT_ATTRIBUTES, &c->Interrupt);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT drvObj, PUNICODE_STRING regPath)
{
    WDF_DRIVER_CONFIG cfg;
    WDF_DRIVER_CONFIG_INIT(&cfg, EvtDeviceAdd);
    return WdfDriverCreate(drvObj, regPath, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}
