/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Sensors of the Mi 10 that are not behind the sensor processor: chip temperature (SM8250 TSENS) and the hall sensor for magnet covers
 * (GpioIo in the ACPI _CRS, read through Windows' GPIO controller). Own virtual HID device with two sensor collections. */
#include "umi_sensors.h"
#include <wdf.h>
#include <vhf.h>
#include "umi_spb.h"

#define TSENS0_PHYS  0x0C263000ULL
#define TSENS1_PHYS  0x0C265000ULL
#define TSENS_SIZE   0x00001000UL
#define HID_RPT_TEMP 2u
#define HID_RPT_HALL 3u
#define HID_RPT_PROX 4u
#define PROX_FAR     50u       /* mm: the farthest the ultrasound tells apart */

#pragma pack(push, 1)
typedef struct _HID_TEMP_FEATURE {
    UCHAR  ReportId;
    UCHAR  ConnType;
    UCHAR  RptState;
    UCHAR  PwrState;
    UCHAR  SnsState;
    USHORT IntervalMs;
    USHORT ChangeSens;
} HID_TEMP_FEATURE;

typedef struct _HID_TEMP_INPUT {
    UCHAR ReportId;
    UCHAR SnsState;
    UCHAR SnsEvent;
    SHORT TempCentiC; /* 0.01 deg C */
} HID_TEMP_INPUT;

typedef struct _HID_HALL_INPUT {
    UCHAR ReportId;
    UCHAR SnsState;
    UCHAR SnsEvent;
    UCHAR Detected;
} HID_HALL_INPUT;

typedef struct _HID_PROX_INPUT {
    UCHAR  ReportId;
    UCHAR  SnsState;
    UCHAR  SnsEvent;
    UCHAR  Detected; /* Windows takes "is something there" from this one */
    USHORT Range;    /* mm */
} HID_PROX_INPUT;
#pragma pack(pop)

static const UCHAR g_BoardDesc[] = {
    /* ---- Environmental Temperature Sensor (0x20 / 0x33) ---- */
    0x05, 0x20,             /* Usage Page (Sensor) */
    0x09, 0x33,             /* Usage (Environmental: Temperature) */
    0xA1, 0x01,             /* Collection (Application) */
      0x85, HID_RPT_TEMP,
      /* Connection Type (0x0309): 1=Integrated, 2=Attached, 3=External */
      0x0A, 0x09, 0x03, 0x15, 0x01, 0x25, 0x03, 0x75, 0x08, 0x95, 0x01,
      0xA1, 0x02,
        0x0A, 0x30, 0x08, 0x0A, 0x31, 0x08, 0x0A, 0x32, 0x08,
        0xB1, 0x00,
      0xC0,
      /* Reporting State (0x0316): 1..6 */
      0x0A, 0x16, 0x03, 0x15, 0x01, 0x25, 0x06, 0x75, 0x08, 0x95, 0x01,
      0xA1, 0x02,
        0x0A, 0x40, 0x08, 0x0A, 0x41, 0x08, 0x0A, 0x42, 0x08,
        0x0A, 0x43, 0x08, 0x0A, 0x44, 0x08, 0x0A, 0x45, 0x08,
        0xB1, 0x00,
      0xC0,
      /* Power State (0x0319): 1..6 */
      0x0A, 0x19, 0x03, 0x15, 0x01, 0x25, 0x06, 0x75, 0x08, 0x95, 0x01,
      0xA1, 0x02,
        0x0A, 0x50, 0x08, 0x0A, 0x51, 0x08, 0x0A, 0x52, 0x08,
        0x0A, 0x53, 0x08, 0x0A, 0x54, 0x08, 0x0A, 0x55, 0x08,
        0xB1, 0x00,
      0xC0,
      /* Sensor State (0x0201): 1..7 */
      0x0A, 0x01, 0x02, 0x15, 0x01, 0x25, 0x07, 0x75, 0x08, 0x95, 0x01,
      0xA1, 0x02,
        0x0A, 0x00, 0x08, 0x0A, 0x01, 0x08, 0x0A, 0x02, 0x08, 0x0A, 0x03, 0x08,
        0x0A, 0x04, 0x08, 0x0A, 0x05, 0x08, 0x0A, 0x06, 0x08,
        0xB1, 0x00,
      0xC0,
      /* Report Interval (0x030E, ms, u16) + Change Sensitivity Abs Temp (0x1434, u16) */
      0x0A, 0x0E, 0x03, 0x15, 0x00, 0x27, 0xFF, 0xFF, 0x00, 0x00, 0x55, 0x00, 0x75, 0x10, 0x95, 0x01, 0xB1, 0x02,
      0x0A, 0x34, 0x14, 0x15, 0x00, 0x27, 0xFF, 0xFF, 0x00, 0x00, 0x55, 0x00, 0x75, 0x10, 0x95, 0x01, 0xB1, 0x02,
      /* Input Report: Sensor State (0x0201) + Sensor Event (0x0202) */
      0x0A, 0x01, 0x02, 0x15, 0x01, 0x25, 0x07, 0x75, 0x08, 0x95, 0x01,
      0xA1, 0x02,
        0x0A, 0x00, 0x08, 0x0A, 0x01, 0x08, 0x0A, 0x02, 0x08, 0x0A, 0x03, 0x08,
        0x0A, 0x04, 0x08, 0x0A, 0x05, 0x08, 0x0A, 0x06, 0x08,
        0x81, 0x00,
      0xC0,
      0x0A, 0x02, 0x02, 0x15, 0x01, 0x25, 0x06, 0x75, 0x08, 0x95, 0x01,
      0xA1, 0x02,
        0x0A, 0x10, 0x08, 0x0A, 0x11, 0x08, 0x0A, 0x12, 0x08,
        0x0A, 0x13, 0x08, 0x0A, 0x14, 0x08, 0x0A, 0x15, 0x08,
        0x81, 0x00,
      0xC0,
      /* Environmental: Temperature (0x0434), 0.01 deg C (Unit Exp -2) */
      0x0A, 0x34, 0x04,
      0x16, 0x01, 0x80,     /* Logical Min (-32767) */
      0x26, 0xFF, 0x7F,     /* Logical Max (32767) */
      0x55, 0x0E,           /* Unit Exponent (-2) */
      0x75, 0x10,           /* Report Size (16) */
      0x95, 0x01,           /* Report Count (1) */
      0x81, 0x02,           /* Input (Data, Var, Abs) */
    0xC0,

    /* ---- Hall Effect / Magnetic Presence Sensor (Usage 0x11) ---- */
    0x05, 0x20,             /* Usage Page (Sensor) */
    0x09, 0x11,             /* Usage (Biometric: Human Presence -> native SensorsHIDClassDriver) */
    0xA1, 0x01,             /* Collection (Application) */
      0x85, 0x03,           /* Report ID (3 = Hall Sensor) */
      /* Connection Type (0x0309) */
      0x0A, 0x09, 0x03, 0x15, 0x01, 0x25, 0x03, 0x75, 0x08, 0x95, 0x01,
      0xA1, 0x02,
        0x0A, 0x30, 0x08, 0x0A, 0x31, 0x08, 0x0A, 0x32, 0x08,
        0xB1, 0x00,
      0xC0,
      /* Reporting State (0x0316) */
      0x0A, 0x16, 0x03, 0x15, 0x01, 0x25, 0x06, 0x75, 0x08, 0x95, 0x01,
      0xA1, 0x02,
        0x0A, 0x40, 0x08, 0x0A, 0x41, 0x08, 0x0A, 0x42, 0x08,
        0x0A, 0x43, 0x08, 0x0A, 0x44, 0x08, 0x0A, 0x45, 0x08,
        0xB1, 0x00,
      0xC0,
      /* Power State (0x0319) */
      0x0A, 0x19, 0x03, 0x15, 0x01, 0x25, 0x06, 0x75, 0x08, 0x95, 0x01,
      0xA1, 0x02,
        0x0A, 0x50, 0x08, 0x0A, 0x51, 0x08, 0x0A, 0x52, 0x08,
        0x0A, 0x53, 0x08, 0x0A, 0x54, 0x08, 0x0A, 0x55, 0x08,
        0xB1, 0x00,
      0xC0,
      /* Sensor State (0x0201) */
      0x0A, 0x01, 0x02, 0x15, 0x01, 0x25, 0x07, 0x75, 0x08, 0x95, 0x01,
      0xA1, 0x02,
        0x0A, 0x00, 0x08, 0x0A, 0x01, 0x08, 0x0A, 0x02, 0x08, 0x0A, 0x03, 0x08,
        0x0A, 0x04, 0x08, 0x0A, 0x05, 0x08, 0x0A, 0x06, 0x08,
        0xB1, 0x00,
      0xC0,
      /* Report Interval (0x030E, u16) + Change Sensitivity (0x14B1, u16) */
      0x0A, 0x0E, 0x03, 0x15, 0x00, 0x27, 0xFF, 0xFF, 0x00, 0x00, 0x55, 0x00, 0x75, 0x10, 0x95, 0x01, 0xB1, 0x02,
      0x0A, 0xB1, 0x14, 0x15, 0x00, 0x27, 0xFF, 0xFF, 0x00, 0x00, 0x55, 0x00, 0x75, 0x10, 0x95, 0x01, 0xB1, 0x02,
      /* Input Report: Sensor State (0x0201) + Sensor Event (0x0202) */
      0x0A, 0x01, 0x02, 0x15, 0x01, 0x25, 0x07, 0x75, 0x08, 0x95, 0x01,
      0xA1, 0x02,
        0x0A, 0x00, 0x08, 0x0A, 0x01, 0x08, 0x0A, 0x02, 0x08, 0x0A, 0x03, 0x08,
        0x0A, 0x04, 0x08, 0x0A, 0x05, 0x08, 0x0A, 0x06, 0x08,
        0x81, 0x00,
      0xC0,
      0x0A, 0x02, 0x02, 0x15, 0x01, 0x25, 0x06, 0x75, 0x08, 0x95, 0x01,
      0xA1, 0x02,
        0x0A, 0x10, 0x08, 0x0A, 0x11, 0x08, 0x0A, 0x12, 0x08,
        0x0A, 0x13, 0x08, 0x0A, 0x14, 0x08, 0x0A, 0x15, 0x08,
        0x81, 0x00,
      0xC0,
      /* Human Presence / Hall Magnet Detected (0x04B1): 0=Open, 1=Magnet/Closed */
      0x0A, 0xB1, 0x04,
      0x15, 0x00, 0x25, 0x01, 0x55, 0x00, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
    0xC0,

    /* ---- Proximity Sensor (0x20 / 0x12), ultrasound by the sound DSP ---- */
    0x05, 0x20,             /* Usage Page (Sensor) */
    0x09, 0x12,             /* Usage (Biometric: Human Proximity) */
    0xA1, 0x01,             /* Collection (Application) */
      0x85, HID_RPT_PROX,
      /* Connection Type (0x0309) */
      0x0A, 0x09, 0x03, 0x15, 0x01, 0x25, 0x03, 0x75, 0x08, 0x95, 0x01,
      0xA1, 0x02,
        0x0A, 0x30, 0x08, 0x0A, 0x31, 0x08, 0x0A, 0x32, 0x08,
        0xB1, 0x00,
      0xC0,
      /* Reporting State (0x0316) */
      0x0A, 0x16, 0x03, 0x15, 0x01, 0x25, 0x06, 0x75, 0x08, 0x95, 0x01,
      0xA1, 0x02,
        0x0A, 0x40, 0x08, 0x0A, 0x41, 0x08, 0x0A, 0x42, 0x08,
        0x0A, 0x43, 0x08, 0x0A, 0x44, 0x08, 0x0A, 0x45, 0x08,
        0xB1, 0x00,
      0xC0,
      /* Power State (0x0319) */
      0x0A, 0x19, 0x03, 0x15, 0x01, 0x25, 0x06, 0x75, 0x08, 0x95, 0x01,
      0xA1, 0x02,
        0x0A, 0x50, 0x08, 0x0A, 0x51, 0x08, 0x0A, 0x52, 0x08,
        0x0A, 0x53, 0x08, 0x0A, 0x54, 0x08, 0x0A, 0x55, 0x08,
        0xB1, 0x00,
      0xC0,
      /* Sensor State (0x0201) */
      0x0A, 0x01, 0x02, 0x15, 0x01, 0x25, 0x07, 0x75, 0x08, 0x95, 0x01,
      0xA1, 0x02,
        0x0A, 0x00, 0x08, 0x0A, 0x01, 0x08, 0x0A, 0x02, 0x08, 0x0A, 0x03, 0x08,
        0x0A, 0x04, 0x08, 0x0A, 0x05, 0x08, 0x0A, 0x06, 0x08,
        0xB1, 0x00,
      0xC0,
      /* Report Interval (0x030E, u16) + Change Sensitivity (0x14B2, u16) */
      0x0A, 0x0E, 0x03, 0x15, 0x00, 0x27, 0xFF, 0xFF, 0x00, 0x00, 0x55, 0x00, 0x75, 0x10, 0x95, 0x01, 0xB1, 0x02,
      0x0A, 0xB2, 0x14, 0x15, 0x00, 0x27, 0xFF, 0xFF, 0x00, 0x00, 0x55, 0x00, 0x75, 0x10, 0x95, 0x01, 0xB1, 0x02,
      /* Input Report: Sensor State (0x0201) + Sensor Event (0x0202) */
      0x0A, 0x01, 0x02, 0x15, 0x01, 0x25, 0x07, 0x75, 0x08, 0x95, 0x01,
      0xA1, 0x02,
        0x0A, 0x00, 0x08, 0x0A, 0x01, 0x08, 0x0A, 0x02, 0x08, 0x0A, 0x03, 0x08,
        0x0A, 0x04, 0x08, 0x0A, 0x05, 0x08, 0x0A, 0x06, 0x08,
        0x81, 0x00,
      0xC0,
      0x0A, 0x02, 0x02, 0x15, 0x01, 0x25, 0x06, 0x75, 0x08, 0x95, 0x01,
      0xA1, 0x02,
        0x0A, 0x10, 0x08, 0x0A, 0x11, 0x08, 0x0A, 0x12, 0x08,
        0x0A, 0x13, 0x08, 0x0A, 0x14, 0x08, 0x0A, 0x15, 0x08,
        0x81, 0x00,
      0xC0,
      /* Human Presence (0x04B1): something is near */
      0x0A, 0xB1, 0x04, 0x15, 0x00, 0x25, 0x01, 0x55, 0x00, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
      /* Human Proximity Range (0x04B2), mm, 0..50 */
      0x0A, 0xB2, 0x04,
      0x15, 0x00, 0x26, 0x32, 0x00, 0x55, 0x0D, 0x75, 0x10, 0x95, 0x01, 0x81, 0x42,
    0xC0
};

static volatile UCHAR  *g_Tsens0, *g_Tsens1;
static VHFHANDLE        g_BoardVhf;
static UMI_SPB          g_BoardPins;   /* pin 0: hall sensor, active low */
static KEVENT           g_BoardStop;
static PKTHREAD         g_BoardThread;
static HID_TEMP_FEATURE g_TempFeat = { HID_RPT_TEMP, 1, 2, 2, 2, 1000, 10 };
static HID_TEMP_INPUT   g_LastTemp = { HID_RPT_TEMP, 2, 4, 3000 };
static HID_TEMP_FEATURE g_HallFeat = { HID_RPT_HALL, 1, 2, 2, 2, 200, 0 };
static HID_TEMP_FEATURE g_ProxFeat = { HID_RPT_PROX, 1, 1, 2, 2, 100, 0 };   /* starts with "no events": the ultrasound is off until somebody asks */
static HID_PROX_INPUT   g_LastProx = { HID_RPT_PROX, 2, 4, 0, PROX_FAR };
static PCALLBACK_OBJECT g_ProxCb;
static PVOID            g_ProxReg;
static BOOLEAN          g_ProxOn;
static HID_HALL_INPUT   g_LastHall = { HID_RPT_HALL, 2, 4, 0 };

/* ---- SM8250 TSENS0 & TSENS1 Reader ---- */

static BOOLEAN ReadTsensSensor(volatile UCHAR *base, ULONG idx, LONG *outDc)
{
    if (!base) return FALSE;
    ULONG st = READ_REGISTER_ULONG((volatile ULONG *)(base + 0x0A0u + idx * 4u));
    if (st == 0xFFFFFFFFu || (st & (1u << 21)) == 0u) return FALSE;
    LONG raw = (LONG)(st & 0xFFFu);
    if (raw & 0x800) raw |= ~0xFFF;
    if (raw < -400 || raw > 1300) return FALSE;
    *outDc = raw;
    return TRUE;
}

static void ReadSm8250Temps(LONG *outGpuDc, LONG *outPeakDc)
{
    LONG gpu = 0, peak = -1000;
    if (ReadTsensSensor(g_Tsens0, 15u, &gpu)) {
        peak = gpu;
    }
    for (ULONG i = 0; i < 16u; i++) {
        LONG t = 0;
        if (ReadTsensSensor(g_Tsens0, i, &t) && t > peak) peak = t;
        if (ReadTsensSensor(g_Tsens1, i, &t) && t > peak) peak = t;
    }
    if (peak == -1000) peak = 300;
    if (outGpuDc) *outGpuDc = gpu;
    if (outPeakDc) *outPeakDc = peak;
}

/* ---- Proximity: the sound driver measures it (it owns the sound DSP, microphone and earpiece). Meeting point: \Callback\UmiProximity,
 * argument 1 = 1 start, 2 stop (from here), 3 distance in 0.1 mm (from the sound driver), 4 sound driver has just started. ---- */
static VOID ProxSwitch(BOOLEAN on)
{
    if (!g_ProxCb) return;
    if (on != g_ProxOn) umi_log("prox: %s (reporting %u power %u)\n", on ? "on" : "off", (u32)g_ProxFeat.RptState, (u32)g_ProxFeat.PwrState);
    g_ProxOn = on;
    if (!on) { g_LastProx.Range = PROX_FAR; g_LastProx.Detected = 0; }
    ExNotifyCallback(g_ProxCb, (PVOID)(ULONG_PTR)(on ? 1 : 2), NULL);
}

static VOID ProxCallback(PVOID Ctx, PVOID A1, PVOID A2)
{
    UNREFERENCED_PARAMETER(Ctx);
    if (A1 == (PVOID)4) { if (g_ProxOn) ExNotifyCallback(g_ProxCb, (PVOID)1, NULL); return; }
    if (A1 != (PVOID)3 || !g_BoardVhf) return;
    ULONG mm = (ULONG)(ULONG_PTR)A2 / 10u;
    g_LastProx.SnsState = 2; g_LastProx.SnsEvent = 4; g_LastProx.Range = mm >= 50u ? 50u : (USHORT)mm; g_LastProx.Detected = mm < 50u;
    HID_XFER_PACKET p = { (PUCHAR)&g_LastProx, sizeof(g_LastProx), HID_RPT_PROX };
    NTSTATUS st = VhfReadReportSubmit(g_BoardVhf, &p);
    umi_log("prox: %u mm -> %s (0x%x)\n", mm, mm >= 50u ? "far" : "near", (u32)st);
}

static VOID BoardVhfGetFeature(PVOID Ctx, VHFOPERATIONHANDLE Op, PVOID Unused, PHID_XFER_PACKET Pkt)
{
    UNREFERENCED_PARAMETER(Ctx); UNREFERENCED_PARAMETER(Unused);
    if (Pkt->reportId == HID_RPT_TEMP && Pkt->reportBufferLen >= sizeof(HID_TEMP_FEATURE)) {
        RtlCopyMemory(Pkt->reportBuffer, &g_TempFeat, sizeof(HID_TEMP_FEATURE));
        VhfAsyncOperationComplete(Op, STATUS_SUCCESS);
    } else if (Pkt->reportId == HID_RPT_HALL && Pkt->reportBufferLen >= sizeof(HID_TEMP_FEATURE)) {
        RtlCopyMemory(Pkt->reportBuffer, &g_HallFeat, sizeof(HID_TEMP_FEATURE));
        VhfAsyncOperationComplete(Op, STATUS_SUCCESS);
    } else if (Pkt->reportId == HID_RPT_PROX && Pkt->reportBufferLen >= sizeof(HID_TEMP_FEATURE)) {
        RtlCopyMemory(Pkt->reportBuffer, &g_ProxFeat, sizeof(HID_TEMP_FEATURE));
        VhfAsyncOperationComplete(Op, STATUS_SUCCESS);
    } else {
        VhfAsyncOperationComplete(Op, STATUS_INVALID_PARAMETER);
    }
}

static VOID BoardVhfSetFeature(PVOID Ctx, VHFOPERATIONHANDLE Op, PVOID Unused, PHID_XFER_PACKET Pkt)
{
    UNREFERENCED_PARAMETER(Ctx); UNREFERENCED_PARAMETER(Unused);
    if (Pkt->reportId == HID_RPT_TEMP && Pkt->reportBufferLen >= sizeof(HID_TEMP_FEATURE)) {
        RtlCopyMemory(&g_TempFeat, Pkt->reportBuffer, sizeof(HID_TEMP_FEATURE));
        g_TempFeat.ReportId = HID_RPT_TEMP;
        g_TempFeat.SnsState = 2;
        VhfAsyncOperationComplete(Op, STATUS_SUCCESS);
    } else if (Pkt->reportId == HID_RPT_HALL && Pkt->reportBufferLen >= sizeof(HID_TEMP_FEATURE)) {
        RtlCopyMemory(&g_HallFeat, Pkt->reportBuffer, sizeof(HID_TEMP_FEATURE));
        g_HallFeat.ReportId = HID_RPT_HALL;
        g_HallFeat.SnsState = 2;
        VhfAsyncOperationComplete(Op, STATUS_SUCCESS);
    } else if (Pkt->reportId == HID_RPT_PROX && Pkt->reportBufferLen >= sizeof(HID_TEMP_FEATURE)) {
        RtlCopyMemory(&g_ProxFeat, Pkt->reportBuffer, sizeof(HID_TEMP_FEATURE));
        g_ProxFeat.ReportId = HID_RPT_PROX;
        g_ProxFeat.SnsState = 2;
        umi_log("prox: set reporting %u power %u interval %u\n", (u32)g_ProxFeat.RptState, (u32)g_ProxFeat.PwrState, (u32)g_ProxFeat.IntervalMs);
        /* reporting 1 and 4 = no events; power 2 = full, 3 = low, 4..6 = asleep / off */
        ProxSwitch(g_ProxFeat.RptState != 1 && g_ProxFeat.RptState != 4 && g_ProxFeat.PwrState <= 3);
        VhfAsyncOperationComplete(Op, STATUS_SUCCESS);
    } else {
        VhfAsyncOperationComplete(Op, STATUS_INVALID_PARAMETER);
    }
}

static VOID BoardVhfGetInputReport(PVOID Ctx, VHFOPERATIONHANDLE Op, PVOID Unused, PHID_XFER_PACKET Pkt)
{
    UNREFERENCED_PARAMETER(Ctx); UNREFERENCED_PARAMETER(Unused);
    if (Pkt->reportId == HID_RPT_TEMP && Pkt->reportBufferLen >= sizeof(HID_TEMP_INPUT)) {
        g_LastTemp.SnsEvent = 5; /* Poll Response */
        RtlCopyMemory(Pkt->reportBuffer, &g_LastTemp, sizeof(HID_TEMP_INPUT));
        VhfAsyncOperationComplete(Op, STATUS_SUCCESS);
    } else if (Pkt->reportId == HID_RPT_HALL && Pkt->reportBufferLen >= sizeof(HID_HALL_INPUT)) {
        g_LastHall.SnsEvent = 5;
        RtlCopyMemory(Pkt->reportBuffer, &g_LastHall, sizeof(HID_HALL_INPUT));
        VhfAsyncOperationComplete(Op, STATUS_SUCCESS);
    } else if (Pkt->reportId == HID_RPT_PROX && Pkt->reportBufferLen >= sizeof(HID_PROX_INPUT)) {
        g_LastProx.SnsEvent = 5;
        RtlCopyMemory(Pkt->reportBuffer, &g_LastProx, sizeof(HID_PROX_INPUT));
        VhfAsyncOperationComplete(Op, STATUS_SUCCESS);
    } else {
        VhfAsyncOperationComplete(Op, STATUS_INVALID_PARAMETER);
    }
}

static VOID BoardThread(PVOID Context)
{
    LARGE_INTEGER t;
    UNREFERENCED_PARAMETER(Context);
    t.QuadPart = -1000LL * 10000LL;
    for (ULONG tick = 0; KeWaitForSingleObject(&g_BoardStop, Executive, KernelMode, FALSE, &t) == STATUS_TIMEOUT; tick++) {
        LONG gpu = 0, peak = 0;
        BOOLEAN level = TRUE;
        ReadSm8250Temps(&gpu, &peak);
        g_LastTemp.ReportId = HID_RPT_TEMP; g_LastTemp.SnsState = 2; g_LastTemp.SnsEvent = 4;
        g_LastTemp.TempCentiC = (SHORT)(peak * 10);
        HID_XFER_PACKET p = { (PUCHAR)&g_LastTemp, sizeof(g_LastTemp), HID_RPT_TEMP };
        VhfReadReportSubmit(g_BoardVhf, &p);
        if (NT_SUCCESS(SpbPinGet(&g_BoardPins, 0, &level))) {
            UCHAR hall = level ? 0u : 1u;
            if (tick == 0 || hall != g_LastHall.Detected) {
                g_LastHall.ReportId = HID_RPT_HALL; g_LastHall.SnsState = 2; g_LastHall.SnsEvent = 4; g_LastHall.Detected = hall;
                HID_XFER_PACKET q = { (PUCHAR)&g_LastHall, sizeof(g_LastHall), HID_RPT_HALL };
                VhfReadReportSubmit(g_BoardVhf, &q);
                umi_log("hall: magnet %u\n", (u32)hall);
            }
        }
        if (tick < 3 || (tick % 60) == 0) umi_log("tsens: gpu=%d peak=%d (0.1 C)\n", (int)gpu, (int)peak);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* A failure here must never stop the sensor processor part. */
void umi_board_start(WDFDEVICE dev, WDFCMRESLIST trans)
{
    PHYSICAL_ADDRESS pa;
    VHF_CONFIG cfg;
    HANDLE th = NULL;
    static WCHAR inst[] = L"UmiBoardSensors";
    KeInitializeEvent(&g_BoardStop, NotificationEvent, FALSE);
    pa.QuadPart = (LONGLONG)TSENS0_PHYS; g_Tsens0 = (volatile UCHAR *)MmMapIoSpace(pa, TSENS_SIZE, MmNonCached);
    pa.QuadPart = (LONGLONG)TSENS1_PHYS; g_Tsens1 = (volatile UCHAR *)MmMapIoSpace(pa, TSENS_SIZE, MmNonCached);
    (void)SpbFind(&g_BoardPins, trans);   /* no I2C here, only the pin list matters */
    NTSTATUS pin = g_BoardPins.PinN ? SpbOpenOne(dev, g_BoardPins.PinId[0], GENERIC_READ, &g_BoardPins.Pin[0]) : STATUS_NOT_FOUND;
    {
        UNICODE_STRING name; OBJECT_ATTRIBUTES oa;
        RtlInitUnicodeString(&name, L"\\Callback\\UmiProximity");
        InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);   /* permanent: the name must survive without an open handle */
        if (NT_SUCCESS(ExCreateCallback(&g_ProxCb, &oa, TRUE, TRUE))) g_ProxReg = ExRegisterCallback(g_ProxCb, ProxCallback, NULL);
    }
    VHF_CONFIG_INIT(&cfg, WdfDeviceWdmGetDeviceObject(dev), sizeof(g_BoardDesc), (PUCHAR)g_BoardDesc);
    cfg.VendorID = 0x2717; cfg.ProductID = 0x8250; cfg.VersionNumber = 0x0100;
    cfg.InstanceID = inst; cfg.InstanceIDLength = sizeof(inst) - sizeof(WCHAR);   /* second virtual HID device of this driver */
    cfg.EvtVhfAsyncOperationGetFeature = BoardVhfGetFeature;
    cfg.EvtVhfAsyncOperationSetFeature = BoardVhfSetFeature;
    cfg.EvtVhfAsyncOperationGetInputReport = BoardVhfGetInputReport;
    NTSTATUS st = VhfCreate(&cfg, &g_BoardVhf);
    if (NT_SUCCESS(st)) st = VhfStart(g_BoardVhf);
    umi_log("board: hall pin 0x%x hid 0x%x\n", (u32)pin, (u32)st);
    if (NT_SUCCESS(st) && NT_SUCCESS(PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, BoardThread, NULL))) {
        ObReferenceObjectByHandle(th, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&g_BoardThread, NULL);
        ZwClose(th);
    }
}

void umi_board_stop(void)
{
    KeSetEvent(&g_BoardStop, IO_NO_INCREMENT, FALSE);
    if (g_BoardThread) { KeWaitForSingleObject(g_BoardThread, Executive, KernelMode, FALSE, NULL); ObDereferenceObject(g_BoardThread); g_BoardThread = NULL; }
    if (g_ProxOn) ProxSwitch(FALSE);
    if (g_ProxReg) { ExUnregisterCallback(g_ProxReg); g_ProxReg = NULL; }
    if (g_BoardVhf) { VhfDelete(g_BoardVhf, TRUE); g_BoardVhf = NULL; }
    if (g_ProxCb) { ObDereferenceObject(g_ProxCb); g_ProxCb = NULL; }
    SpbClose(&g_BoardPins);
    if (g_Tsens0) { MmUnmapIoSpace((PVOID)g_Tsens0, TSENS_SIZE); g_Tsens0 = NULL; }
    if (g_Tsens1) { MmUnmapIoSpace((PVOID)g_Tsens1, TSENS_SIZE); g_Tsens1 = NULL; }
}
