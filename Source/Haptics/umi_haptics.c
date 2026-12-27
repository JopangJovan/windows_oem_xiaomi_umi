/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Xiaomi Mi 10 (umi) AW8697 LRA Haptics + SM8250 TSENS Temperature Sensor Driver
 *
 * Hardware:
 *   - AW8697 Haptic Driver IC on QUPv3 SE11 I2C (bit-banged via TLMM_SOUTH 0x0F500000):
 *       GPIO 60 = SDA, GPIO 61 = SCL, GPIO 130 = RESET (active low), I2C 7-bit addr = 0x5A
 *   - SM8250 TSENS0 (0x0C263000) & TSENS1 (0x0C265000) die temperature sensors
 *
 * Interfaces:
 *   - VHF HID Top-Level Collection 1: Usage Page 0x0E Simple Haptics Controller
 *   - VHF HID Top-Level Collection 2: Usage Page 0x20 Environmental: Temperature Sensor
 *   - Windows Hardware Notification vibrator (HwNClx): Windows.Devices.Haptics.VibrationDevice, same interface as Qualcomm qchwnhaptics
 *   - Symbolic link \\.\UmiHaptics with IOCTL_UMI_HAPTICS_BUZZ & IOCTL_UMI_HAPTICS_INFO
 */

#include <ntddk.h>
#include <wdf.h>
#include <vhf.h>
#include <initguid.h>
#include <hwn.h>
#include <hwnclx.h>
#include <stdarg.h>

#define UMI_HAP_TAG             'paHU'

/* SM8250 TLMM SOUTH (GPIO 60, 61, 130) */
#define TLMM_SOUTH_PHYS         0x0F500000ULL
#define TLMM_SOUTH_SIZE         0x00100000UL
#define GPIO_CFG(pin)           ((pin) * 0x1000u)
#define GPIO_IO(pin)            ((pin) * 0x1000u + 4u)
#define CFG_OUTPUT              (1u << 9)
#define CFG_4MA                 (1u << 6)

#define HAP_I2C_SDA             60u
#define HAP_I2C_SCL             61u
#define HAP_RST_GPIO            130u
#define AW8697_ADDR             0x5Au

/* AW8697 Registers */
#define AW8697_REG_ID           0x00u
#define AW8697_REG_SYSINTM      0x03u
#define AW8697_REG_SYSCTRL      0x04u
#define AW8697_REG_GO           0x05u
#define AW8697_REG_RTP_DATA     0x06u
#define AW8697_REG_WAVSEQ1      0x07u
#define AW8697_REG_WAVSEQ2      0x08u
#define AW8697_REG_WAVLOOP1     0x0Fu
#define AW8697_REG_BASE_ADDRH   0x21u
#define AW8697_REG_BASE_ADDRL   0x22u
#define AW8697_REG_FIFO_AEH     0x23u
#define AW8697_REG_FIFO_AEL     0x24u
#define AW8697_REG_FIFO_AFH     0x25u
#define AW8697_REG_FIFO_AFL     0x26u
#define AW8697_REG_PWMDBG       0x29u
#define AW8697_REG_DATCTRL      0x2Bu
#define AW8697_REG_PRCTMODE     0x2Du
#define AW8697_REG_BSTDBG1      0x31u
#define AW8697_REG_BSTDBG2      0x32u
#define AW8697_REG_BSTDBG3      0x33u
#define AW8697_REG_BSTCFG       0x34u
#define AW8697_REG_ANADBG       0x37u
#define AW8697_REG_DATDBG       0x39u
#define AW8697_REG_BSTDBG4      0x3Au
#define AW8697_REG_RAMADDRH     0x40u
#define AW8697_REG_RAMADDRL     0x41u
#define AW8697_REG_RAMDATA      0x42u
#define AW8697_REG_GLB_STATE    0x46u
#define AW8697_REG_BST_AUTO     0x47u
#define AW8697_REG_CONT_CTRL    0x48u
#define AW8697_REG_F_PRE_H      0x49u
#define AW8697_REG_F_PRE_L      0x4Au
#define AW8697_REG_TD_H         0x4Bu
#define AW8697_REG_TD_L         0x4Cu
#define AW8697_REG_TSET         0x4Du
#define AW8697_REG_R_SPARE      0x5Du
#define AW8697_REG_ZC_THRSH_H   0x72u
#define AW8697_REG_ZC_THRSH_L   0x73u
#define AW8697_REG_BEMF_NUM     0x78u
#define AW8697_REG_TIME_NZC     0x7Au
#define AW8697_REG_DRV_LVL      0x7Bu
#define AW8697_REG_DRV_LVL_OV   0x7Cu

/* SM8250 TSENS0 & TSENS1 TM blocks */
#define TSENS0_PHYS             0x0C263000ULL
#define TSENS1_PHYS             0x0C265000ULL
#define TSENS_SIZE              0x00001000UL

/* IOCTLs on \\.\UmiHaptics */
#define IOCTL_UMI_HAPTICS_BUZZ  CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_UMI_HAPTICS_INFO  CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)

typedef struct _UMI_BUZZ_REQ {
    ULONG DurationMs;
    ULONG Strength; /* 1..127, 0 = default (50) */
} UMI_BUZZ_REQ;

typedef struct _UMI_HAPTICS_INFO {
    ULONG ChipId;
    LONG  GpuTempDc;   /* deci-Celsius (e.g. 385 = 38.5 C) */
    LONG  SocPeakDc;   /* deci-Celsius */
    ULONG BuzzCount;
} UMI_HAPTICS_INFO;

/* VHF Report IDs */
#define HID_RPT_HAPTICS         1u
#define HID_RPT_TEMP            2u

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

typedef struct _HID_HAPTICS_OUT {
    UCHAR  ReportId;
    USHORT WaveformId;
    UCHAR  Intensity; /* 0..100 */
} HID_HAPTICS_OUT;
#pragma pack(pop)

/* Dual-collection HID Report Descriptor:
 *   COL01 (ID 1): Usage Page 0x0E (Haptics) -> Simple Haptics Controller (0x01)
 *   COL02 (ID 2): Usage Page 0x20 (Sensors) -> Environmental: Temperature (0x33)
 */
static const UCHAR g_HidDesc[] = {
    /* ---- Collection 1: Simple Haptics Controller (0x0E / 0x01) ---- */
    0x05, 0x0E,             /* Usage Page (Haptics) */
    0x09, 0x01,             /* Usage (Simple Haptics Controller) */
    0xA1, 0x01,             /* Collection (Application) */
      0x85, HID_RPT_HAPTICS,
      0x09, 0x21,           /* Usage (Manual Trigger) */
      0x15, 0x00,           /* Logical Min (0) */
      0x26, 0xFF, 0x7F,     /* Logical Max (32767) */
      0x75, 0x10,           /* Report Size (16) */
      0x95, 0x01,           /* Report Count (1) */
      0x91, 0x02,           /* Output (Data, Var, Abs) */
      0x09, 0x23,           /* Usage (Intensity) */
      0x15, 0x00,           /* Logical Min (0) */
      0x25, 0x64,           /* Logical Max (100) */
      0x75, 0x08,           /* Report Size (8) */
      0x95, 0x01,           /* Report Count (1) */
      0x91, 0x02,           /* Output (Data, Var, Abs) */
    0xC0,

    /* ---- Collection 2: Environmental Temperature Sensor (0x20 / 0x33) ---- */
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

    /* ---- Collection 3: Hall Effect / Magnetic Presence Sensor (TLMM_NORTH GPIO 14, Usage 0x11) ---- */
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
    0xC0
};

#define TLMM_NORTH_PHYS  0x0F100000ULL
#define TLMM_NORTH_SIZE  0x00020000u
#define HALL_GPIO        14u
#define HID_RPT_HALL     3u

#pragma pack(push, 1)
typedef struct _HID_HALL_INPUT {
    UCHAR ReportId;
    UCHAR SnsState;
    UCHAR SnsEvent;
    UCHAR Detected;
} HID_HALL_INPUT;
#pragma pack(pop)

static volatile UCHAR *g_TlmmNorth = NULL;
static HID_TEMP_FEATURE g_HallFeat = { HID_RPT_HALL, 1, 2, 2, 2, 200, 0 };
static HID_HALL_INPUT   g_LastHall = { HID_RPT_HALL, 2, 4, 0 };

static volatile UCHAR *g_TlmmSouth = NULL;
static volatile UCHAR *g_Tsens0 = NULL;
static volatile UCHAR *g_Tsens1 = NULL;
static VHFHANDLE       g_Vhf = NULL;
static FAST_MUTEX      g_I2cLock;
static UCHAR           g_ChipId = 0;
static volatile LONG   g_BuzzCount = 0;
static volatile BOOLEAN g_StopThread = FALSE;
static PKTHREAD        g_PollThread = NULL;
static KEVENT          g_WakeEvent;
static volatile LONG   g_PendingBuzzMs = 0;
static volatile LONG   g_PendingStrength = 50;

static HID_TEMP_FEATURE g_TempFeat = { HID_RPT_TEMP, 1, 2, 2, 2, 1000, 10 };
static HID_TEMP_INPUT   g_LastTemp = { HID_RPT_TEMP, 2, 4, 3000 };

static HANDLE g_LogHandle = NULL;

static void HapLogInit(void)
{
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    RtlInitUnicodeString(&path, L"\\SystemRoot\\Temp\\umi-haptics.log");
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    ZwCreateFile(&g_LogHandle, FILE_GENERIC_WRITE | SYNCHRONIZE, &oa, &iosb, NULL,
                 FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                 FILE_OVERWRITE_IF, FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH, NULL, 0);
}

static void HapLog(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    int len = 0;
    va_start(ap, fmt);
    const char *p = fmt;
    while (*p && len < (int)sizeof(buf) - 2) {
        if (*p == '%' && p[1]) {
            p++;
            if (*p == 'u' || *p == 'd') {
                int is_signed = (*p == 'd');
                long long v = is_signed ? (long long)va_arg(ap, int) : (long long)va_arg(ap, unsigned int);
                if (is_signed && v < 0) { buf[len++] = '-'; v = -v; }
                char tmp[24]; int n = 0;
                unsigned long long uv = (unsigned long long)v;
                do { tmp[n++] = (char)('0' + (uv % 10)); uv /= 10; } while (uv && n < 24);
                while (n-- > 0 && len < (int)sizeof(buf) - 2) buf[len++] = tmp[n];
            } else if (*p == 'x' || *p == 'X') {
                unsigned int v = va_arg(ap, unsigned int);
                const char *hex = (*p == 'X') ? "0123456789ABCDEF" : "0123456789abcdef";
                char tmp[16]; int n = 0;
                do { tmp[n++] = hex[v & 0xF]; v >>= 4; } while (v && n < 16);
                while (n-- > 0 && len < (int)sizeof(buf) - 2) buf[len++] = tmp[n];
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
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL, "umi-hap: %s", buf);
    if (g_LogHandle && KeGetCurrentIrql() == PASSIVE_LEVEL) {
        IO_STATUS_BLOCK iosb;
        ZwWriteFile(g_LogHandle, NULL, NULL, NULL, &iosb, buf, (ULONG)len, NULL, NULL);
    }
}

static __inline ULONG Rd32(volatile UCHAR *base, ULONG off)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(base + off));
}

static __inline void Wr32(volatile UCHAR *base, ULONG off, ULONG val)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(base + off), val);
}

static __inline void SleepMs(ULONG ms)
{
    LARGE_INTEGER it;
    it.QuadPart = -(LONGLONG)ms * 10000LL;
    KeDelayExecutionThread(KernelMode, FALSE, &it);
}

/* ---- Bit-banged I2C on TLMM_SOUTH GPIO 60 (SDA) / GPIO 61 (SCL) ---- */

static ULONG g_SavedCfg[2], g_SavedIo[2];

static void I2cLine(ULONG pin, BOOLEAN release)
{
    Wr32(g_TlmmSouth, GPIO_IO(pin), 0u);
    Wr32(g_TlmmSouth, GPIO_CFG(pin), release ? 0u : CFG_OUTPUT);
}

static BOOLEAN I2cLevel(ULONG pin)
{
    return (Rd32(g_TlmmSouth, GPIO_IO(pin)) & 1u) != 0u;
}

static BOOLEAN I2cTake(void)
{
    ULONG pins[2] = { HAP_I2C_SDA, HAP_I2C_SCL };
    for (ULONG i = 0; i < 2; i++) {
        g_SavedCfg[i] = Rd32(g_TlmmSouth, GPIO_CFG(pins[i]));
        g_SavedIo[i]  = Rd32(g_TlmmSouth, GPIO_IO(pins[i]));
    }
    I2cLine(HAP_I2C_SDA, TRUE);
    I2cLine(HAP_I2C_SCL, TRUE);
    KeStallExecutionProcessor(10);
    if (!I2cLevel(HAP_I2C_SDA) || !I2cLevel(HAP_I2C_SCL)) {
        for (ULONG i = 0; i < 2; i++) {
            Wr32(g_TlmmSouth, GPIO_IO(pins[i]), g_SavedIo[i] & 2u);
            Wr32(g_TlmmSouth, GPIO_CFG(pins[i]), g_SavedCfg[i]);
        }
        return FALSE;
    }
    return TRUE;
}

static void I2cGive(void)
{
    ULONG pins[2] = { HAP_I2C_SDA, HAP_I2C_SCL };
    for (ULONG i = 0; i < 2; i++) {
        Wr32(g_TlmmSouth, GPIO_IO(pins[i]), g_SavedIo[i] & 2u);
        Wr32(g_TlmmSouth, GPIO_CFG(pins[i]), g_SavedCfg[i]);
    }
}

static void I2cStart(void)
{
    I2cLine(HAP_I2C_SDA, TRUE);
    I2cLine(HAP_I2C_SCL, TRUE);
    KeStallExecutionProcessor(5);
    I2cLine(HAP_I2C_SDA, FALSE);
    KeStallExecutionProcessor(5);
    I2cLine(HAP_I2C_SCL, FALSE);
    KeStallExecutionProcessor(5);
}

static void I2cStop(void)
{
    I2cLine(HAP_I2C_SDA, FALSE);
    KeStallExecutionProcessor(5);
    I2cLine(HAP_I2C_SCL, TRUE);
    KeStallExecutionProcessor(5);
    I2cLine(HAP_I2C_SDA, TRUE);
    KeStallExecutionProcessor(5);
}

static BOOLEAN I2cBit(BOOLEAN out)
{
    I2cLine(HAP_I2C_SDA, out);
    KeStallExecutionProcessor(5);
    I2cLine(HAP_I2C_SCL, TRUE);
    for (ULONG w = 0; !I2cLevel(HAP_I2C_SCL) && w < 100; w++) {
        KeStallExecutionProcessor(5);
    }
    KeStallExecutionProcessor(5);
    BOOLEAN in = I2cLevel(HAP_I2C_SDA);
    I2cLine(HAP_I2C_SCL, FALSE);
    return in;
}

static BOOLEAN I2cWriteByte(UCHAR b)
{
    for (int bit = 7; bit >= 0; bit--) {
        I2cBit(((b >> bit) & 1) != 0);
    }
    return !I2cBit(TRUE); /* ACK = 0 */
}

static UCHAR I2cReadByte(BOOLEAN ack)
{
    UCHAR b = 0;
    for (int bit = 7; bit >= 0; bit--) {
        if (I2cBit(TRUE)) b |= (UCHAR)(1u << bit);
    }
    I2cBit(!ack);
    return b;
}

static BOOLEAN AwWriteReg(UCHAR reg, UCHAR val)
{
    if (!g_TlmmSouth || !I2cTake()) return FALSE;
    I2cStart();
    BOOLEAN ok = I2cWriteByte((UCHAR)(AW8697_ADDR << 1)) &&
                 I2cWriteByte(reg) &&
                 I2cWriteByte(val);
    I2cStop();
    I2cGive();
    return ok;
}

static BOOLEAN AwWriteBurst(UCHAR reg, const UCHAR *data, ULONG len)
{
    if (!g_TlmmSouth || !I2cTake()) return FALSE;
    I2cStart();
    BOOLEAN ok = I2cWriteByte((UCHAR)(AW8697_ADDR << 1)) && I2cWriteByte(reg);
    for (ULONG i = 0; ok && i < len; i++) {
        ok = I2cWriteByte(data[i]);
    }
    I2cStop();
    I2cGive();
    return ok;
}

static BOOLEAN AwReadReg(UCHAR reg, UCHAR *val)
{
    if (!g_TlmmSouth || !I2cTake()) return FALSE;
    I2cStart();
    BOOLEAN ok = I2cWriteByte((UCHAR)(AW8697_ADDR << 1)) &&
                 I2cWriteByte(reg);
    if (ok) {
        I2cStart();
        ok = I2cWriteByte((UCHAR)((AW8697_ADDR << 1) | 1u));
        if (ok) *val = I2cReadByte(FALSE);
    }
    I2cStop();
    I2cGive();
    return ok;
}

static BOOLEAN AwWriteBits(UCHAR reg, UCHAR mask, UCHAR bits)
{
    UCHAR cur = 0;
    if (!AwReadReg(reg, &cur)) return FALSE;
    cur = (UCHAR)((cur & mask) | bits);
    return AwWriteReg(reg, cur);
}

/* ---- AW8697 Reset, Boosted SRAM Upload, Crisp RAM Click & CONT Buzz ---- */

/* 35-sample half-sine lookup @ 12 kHz = 171.4..172.4 Hz Mi 10 X-axis LRA (proven WAVDAT_MODE_1X) */
static const signed char g_HalfSine35[35] = {
      0,  11,  23,  34,  45,  55,  65,  75,  84,  92,
     99, 106, 112, 117, 121, 124, 126, 127, 127, 126,
    124, 121, 117, 112, 106,  99,  92,  84,  75,  65,
     55,  45,  34,  23,  11
};

static BOOLEAN g_SramLoaded = FALSE;

static void Aw8697LoadSramLocked(void)
{
    /* Build 3 razor-crisp 172.4 Hz X-axis linear waveforms @ 12 kHz (proven WAVDAT_MODE_1X = 0x42):
     *   Wave 1 (84 samples,  7.0ms): 1.0 full cycle (+127/-127) + 14-sample hard active brake (+85) -> dry mechanical tick!
     *   Wave 2 (119 samples, 9.9ms): 1.5 cycles + sharp active brake -> punchy key snap
     *   Wave 3 (154 samples, 12.8ms): 2.0 cycles + sharp active brake -> strong confirm
     */
    const USHORT base = 0x0800u;
    const USHORT hdrLen = 1u + 3u * 4u; /* 13 bytes */
    const USHORT w1Start = base + hdrLen;
    const USHORT w1Len   = 84u;
    const USHORT w2Start = w1Start + w1Len;
    const USHORT w2Len   = 119u;
    const USHORT w3Start = w2Start + w2Len;
    const USHORT w3Len   = 154u;

    /* Enable RAMINIT (SYSCTRL bit 5) and enter standby */
    AwWriteBits(AW8697_REG_SYSCTRL, (UCHAR)(~(1u << 5)), (UCHAR)(1u << 5));
    AwWriteReg(AW8697_REG_GO, 0x00u);
    AwWriteBits(AW8697_REG_SYSCTRL, (UCHAR)(~1u), 1u);

    /* Configure SRAM base address (0x0800) and FIFO thresholds */
    AwWriteReg(AW8697_REG_BASE_ADDRH, (UCHAR)(base >> 8));
    AwWriteReg(AW8697_REG_BASE_ADDRL, (UCHAR)(base & 0xFFu));
    AwWriteReg(AW8697_REG_FIFO_AEH, (UCHAR)((base >> 2) >> 8));
    AwWriteReg(AW8697_REG_FIFO_AEL, (UCHAR)((base >> 2) & 0xFFu));
    AwWriteReg(AW8697_REG_FIFO_AFH, (UCHAR)((base - (base >> 2)) >> 8));
    AwWriteReg(AW8697_REG_FIFO_AFL, (UCHAR)((base - (base >> 2)) & 0xFFu));

    AwWriteReg(AW8697_REG_RAMADDRH, (UCHAR)(base >> 8));
    AwWriteReg(AW8697_REG_RAMADDRL, (UCHAR)(base & 0xFFu));

    /* Header: version 0x05 + 3 x (start_hi, start_lo, end_hi, end_lo) */
    UCHAR hdr[13] = {
        0x05u,
        (UCHAR)(w1Start >> 8), (UCHAR)(w1Start & 0xFFu), (UCHAR)((w1Start + w1Len - 1u) >> 8), (UCHAR)((w1Start + w1Len - 1u) & 0xFFu),
        (UCHAR)(w2Start >> 8), (UCHAR)(w2Start & 0xFFu), (UCHAR)((w2Start + w2Len - 1u) >> 8), (UCHAR)((w2Start + w2Len - 1u) & 0xFFu),
        (UCHAR)(w3Start >> 8), (UCHAR)(w3Start & 0xFFu), (UCHAR)((w3Start + w3Len - 1u) >> 8), (UCHAR)((w3Start + w3Len - 1u) & 0xFFu),
    };
    for (ULONG i = 0; i < sizeof(hdr); i++) AwWriteReg(AW8697_REG_RAMDATA, hdr[i]);

    /* Wave 1 (84 samples = 7.0ms): 1.0 full cycle + hard active brake */
    for (ULONG i = 0; i < 35u; i++) AwWriteReg(AW8697_REG_RAMDATA, (UCHAR)g_HalfSine35[i]);
    for (ULONG i = 0; i < 35u; i++) AwWriteReg(AW8697_REG_RAMDATA, (UCHAR)(-g_HalfSine35[i]));
    for (ULONG i = 0; i < 14u; i++) AwWriteReg(AW8697_REG_RAMDATA, (UCHAR)((signed char)((g_HalfSine35[(i * 34u) / 13u] * 85) / 127)));

    /* Wave 2 (119 samples = 9.9ms): 1.5 cycles + sharp active brake */
    for (ULONG i = 0; i < 35u; i++) AwWriteReg(AW8697_REG_RAMDATA, (UCHAR)g_HalfSine35[i]);
    for (ULONG i = 0; i < 35u; i++) AwWriteReg(AW8697_REG_RAMDATA, (UCHAR)(-g_HalfSine35[i]));
    for (ULONG i = 0; i < 35u; i++) AwWriteReg(AW8697_REG_RAMDATA, (UCHAR)((signed char)((g_HalfSine35[i] * 100) / 127)));
    for (ULONG i = 0; i < 14u; i++) AwWriteReg(AW8697_REG_RAMDATA, (UCHAR)((signed char)((-g_HalfSine35[(i * 34u) / 13u] * 80) / 127)));

    /* Wave 3 (154 samples = 12.8ms): 2.0 cycles + sharp active brake */
    for (ULONG c = 0; c < 2u; c++) {
        for (ULONG i = 0; i < 35u; i++) AwWriteReg(AW8697_REG_RAMDATA, (UCHAR)g_HalfSine35[i]);
        for (ULONG i = 0; i < 35u; i++) AwWriteReg(AW8697_REG_RAMDATA, (UCHAR)(-g_HalfSine35[i]));
    }
    for (ULONG i = 0; i < 14u; i++) AwWriteReg(AW8697_REG_RAMDATA, (UCHAR)((signed char)((g_HalfSine35[(i * 34u) / 13u] * 75) / 127)));

    /* Disable RAMINIT */
    AwWriteBits(AW8697_REG_SYSCTRL, (UCHAR)(~(1u << 5)), 0u);
    g_SramLoaded = TRUE;
}

static BOOLEAN g_FwRamLoaded = FALSE;

static UCHAR *Aw8697ReadBinFile(ULONG *outSz)
{
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE h = NULL;
    FILE_STANDARD_INFORMATION fsi;
    *outSz = 0;

    RtlInitUnicodeString(&path, L"\\SystemRoot\\System32\\drivers\\umi-haptics\\aw8697_haptic.bin");
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateFile(&h, FILE_GENERIC_READ | SYNCHRONIZE, &oa, &iosb, NULL,
                                 FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OPEN,
                                 FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0))) {
        return NULL;
    }
    if (!NT_SUCCESS(ZwQueryInformationFile(h, &iosb, &fsi, sizeof(fsi), FileStandardInformation)) ||
        fsi.EndOfFile.QuadPart < 16 || fsi.EndOfFile.QuadPart > 16384) {
        ZwClose(h);
        return NULL;
    }
    ULONG sz = (ULONG)fsi.EndOfFile.QuadPart;
    UCHAR *buf = (UCHAR *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sz, UMI_HAP_TAG);
    if (!buf) { ZwClose(h); return NULL; }
    NTSTATUS st = ZwReadFile(h, NULL, NULL, NULL, &iosb, buf, sz, NULL, NULL);
    ZwClose(h);
    if (!NT_SUCCESS(st) || iosb.Information != sz) {
        ExFreePoolWithTag(buf, UMI_HAP_TAG);
        return NULL;
    }
    *outSz = sz;
    return buf;
}

static void Aw8697UploadBinLocked(const UCHAR *buf, ULONG sz)
{
    /* Exact aw8697_container_update() from Linux aw8697.c:
     *   baseaddr_shift = 2  (buf[2..3] = SRAM base address)
     *   ram_shift      = 4  (buf[4..sz-1] = SRAM image)
     */
    USHORT base = (USHORT)((buf[2] << 8) | buf[3]);
    AwWriteBits(AW8697_REG_SYSCTRL, (UCHAR)(~(1u << 5)), (UCHAR)(1u << 5)); /* RAMINIT EN */
    AwWriteReg(AW8697_REG_GO, 0x00u);
    AwWriteBits(AW8697_REG_SYSCTRL, (UCHAR)(~1u), 1u); /* standby */
    AwWriteReg(AW8697_REG_BASE_ADDRH, buf[2]);
    AwWriteReg(AW8697_REG_BASE_ADDRL, buf[3]);
    AwWriteReg(AW8697_REG_FIFO_AEH, (UCHAR)((base >> 2) >> 8));
    AwWriteReg(AW8697_REG_FIFO_AEL, (UCHAR)((base >> 2) & 0xFFu));
    AwWriteReg(AW8697_REG_FIFO_AFH, (UCHAR)((base - (base >> 2)) >> 8));
    AwWriteReg(AW8697_REG_FIFO_AFL, (UCHAR)((base - (base >> 2)) & 0xFFu));
    AwWriteReg(AW8697_REG_RAMADDRH, buf[2]);
    AwWriteReg(AW8697_REG_RAMADDRL, buf[3]);
    for (ULONG i = 4; i < sz; ) {
        ULONG chunk = sz - i;
        if (chunk > 32u) chunk = 32u;
        AwWriteBurst(AW8697_REG_RAMDATA, &buf[i], chunk);
        i += chunk;
    }
    AwWriteBits(AW8697_REG_SYSCTRL, (UCHAR)(~(1u << 5)), 0u); /* RAMINIT OFF */
    g_FwRamLoaded = TRUE;
    g_SramLoaded = TRUE;
}

static BOOLEAN Aw8697Init(void)
{
    if (!g_TlmmSouth) return FALSE;
    ULONG fwSz = 0;
    UCHAR *fwBuf = Aw8697ReadBinFile(&fwSz); /* PASSIVE_LEVEL before FastMutex! */

    ExAcquireFastMutex(&g_I2cLock);

    /* Hardware reset via GPIO 130 (active low) */
    Wr32(g_TlmmSouth, GPIO_CFG(HAP_RST_GPIO), CFG_OUTPUT | CFG_4MA);
    Wr32(g_TlmmSouth, GPIO_IO(HAP_RST_GPIO), 0u);
    SleepMs(2);
    Wr32(g_TlmmSouth, GPIO_IO(HAP_RST_GPIO), 2u);
    SleepMs(5);

    UCHAR id = 0;
    BOOLEAN ok = FALSE;
    for (ULONG attempt = 0; attempt < 5; attempt++) {
        if (AwReadReg(AW8697_REG_ID, &id) && id != 0x00 && id != 0xFF) {
            ok = TRUE;
            break;
        }
        SleepMs(2);
    }
    g_ChipId = ok ? id : 0;

    if (ok) {
        /* Exact aw8697_haptic_init() boost & analog setup from Linux aw8697.c */
        AwWriteBits(AW8697_REG_PWMDBG, (UCHAR)(~(3u << 5)), (UCHAR)(2u << 5)); /* 24kHz PWM */
        AwWriteReg(AW8697_REG_PRCTMODE, 0x00u);                                /* motor protect off */
        AwWriteReg(AW8697_REG_BSTDBG1, 0x30u);
        AwWriteReg(AW8697_REG_BSTDBG2, 0xEBu);
        AwWriteReg(AW8697_REG_BSTDBG3, 0xD4u);
        AwWriteReg(AW8697_REG_TSET, 0x12u);
        AwWriteReg(AW8697_REG_R_SPARE, 0x68u);
        AwWriteBits(AW8697_REG_ANADBG, (UCHAR)(~(3u << 2)), (UCHAR)(3u << 2)); /* IOC 4.65A */
        AwWriteBits(AW8697_REG_BSTCFG, (UCHAR)(~7u), 0x04u);                   /* default peak cur */
        AwWriteBits(AW8697_REG_BSTDBG4, (UCHAR)(~(31u << 1)), (UCHAR)(0x0Cu << 1)); /* umi DTS 0x0C */
        AwWriteBits(AW8697_REG_BST_AUTO, (UCHAR)(~1u), 0u);
        AwWriteBits(AW8697_REG_SYSINTM, (UCHAR)(~(1u << 2)), (UCHAR)(1u << 2));
        if (fwBuf && fwSz >= 16) {
            Aw8697UploadBinLocked(fwBuf, fwSz);
        } else {
            Aw8697LoadSramLocked();
        }
        AwWriteBits(AW8697_REG_SYSCTRL, (UCHAR)(~1u), 1u); /* standby */
    }

    ExReleaseFastMutex(&g_I2cLock);
    if (fwBuf) ExFreePoolWithTag(fwBuf, UMI_HAP_TAG);
    HapLog("aw8697: probe ok=%u chip_id=0x%x fw_bin=%u (%uB)\n", ok ? 1u : 0u, (ULONG)g_ChipId, g_FwRamLoaded ? 1u : 0u, fwSz);
    return ok;
}

static BOOLEAN Aw8697PlayRam(UCHAR waveId, UCHAR gain)
{
    if (!g_TlmmSouth || g_ChipId == 0 || (!g_SramLoaded && !g_FwRamLoaded)) return FALSE;
    if (waveId < 1u || (!g_FwRamLoaded && waveId > 3u) || waveId > 127u) waveId = 1u;
    if (gain == 0u) gain = 0x80u; /* 1.0x unity per aw8697.rs */

    ExAcquireFastMutex(&g_I2cLock);
    AwWriteReg(AW8697_REG_GO, 0x00u);
    /* Factory aw8697_haptic.bin uses 12kHz (WAVDAT_MODE_1X = 1<<6 -> SYSCTRL = 0x42) for true ~172Hz LRA resonance */
    AwWriteReg(AW8697_REG_SYSCTRL, 0x42u);
    AwWriteBits(AW8697_REG_BSTDBG4, (UCHAR)(~(31u << 1)), (UCHAR)(0x0Cu << 1)); /* umi DTS vib_bst_vol_ram = 0x0C */
    AwWriteReg(AW8697_REG_DATDBG, gain);
    AwWriteReg(AW8697_REG_WAVSEQ1, waveId);
    AwWriteReg(AW8697_REG_WAVSEQ2, 0x00u);
    AwWriteReg(AW8697_REG_WAVLOOP1, 0x00u);
    AwWriteReg(AW8697_REG_GO, 0x01u);

    LONG cnt = InterlockedIncrement(&g_BuzzCount);
    ExReleaseFastMutex(&g_I2cLock);
    if (cnt <= 10 || (cnt % 50) == 0) {
        HapLog("aw8697: ram #%d wave=%u gain=0x%x fw=%u\n", cnt, (ULONG)waveId, (ULONG)gain, g_FwRamLoaded ? 1u : 0u);
    }
    return TRUE;
}

/* 140-sample (5.8ms @ 24kHz) pure Hann-windowed 172.4Hz linear X-axis click (RTP DAC) */
static const signed char g_RtpClick140[140] = {
      0,   0,   0,   1,   1,   2,   3,   4,   6,   8,  10,  12,  15,  18,  21,  25,  29,  33,  37,  41,
     46,  50,  55,  60,  64,  69,  74,  78,  82,  87,  91,  94,  98, 101, 104, 106, 108, 109, 110, 110,
    110, 109, 108, 106, 103, 100,  96,  92,  87,  82,  76,  70,  63,  56,  49,  41,  33,  25,  17,   8,
      0,  -9, -17, -26, -34, -43, -51, -59, -66, -73, -80, -86, -91, -96,-100,-103,-106,-108,-109,-110,
   -110,-109,-107,-105,-102, -98, -94, -90, -85, -79, -74, -68, -62, -56, -50, -44, -39, -33, -28, -23,
    -19, -15, -11,  -8,  -6,  -4,  -2,  -1,   0,   0,   0,   1,   1,   2,   3,   4,   5,   6,   7,   7,
      7,   6,   5,   4,   3,   2,   1,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0
};

static BOOLEAN Aw8697PlayRtpClick(ULONG strength)
{
    if (!g_TlmmSouth || g_ChipId == 0) return FALSE;
    UCHAR gain = (strength > 0u && strength <= 128u) ? (UCHAR)strength : 0x6Cu;

    ExAcquireFastMutex(&g_I2cLock);
    /* Enter RTP mode: WAVDAT_MODE_2X (24kHz) | PLAY_MODE_RTP (1<<2) | BST_MODE_BOOST (1<<1) | ACTIVE (0) = 0x06 */
    AwWriteReg(AW8697_REG_GO, 0x00u);
    AwWriteReg(AW8697_REG_SYSCTRL, 0x06u);
    AwWriteBits(AW8697_REG_BSTDBG4, (UCHAR)(~(31u << 1)), (UCHAR)(0x0Cu << 1)); /* umi DTS vib_bst_vol_rtp = 0x0C */
    AwWriteReg(AW8697_REG_DATDBG, gain);
    AwWriteReg(AW8697_REG_GO, 0x01u);
    AwWriteBurst(AW8697_REG_RTP_DATA, (const UCHAR *)g_RtpClick140, sizeof(g_RtpClick140));
    SleepMs(7);
    AwWriteReg(AW8697_REG_GO, 0x00u);
    AwWriteBits(AW8697_REG_SYSCTRL, (UCHAR)(~1u), 1u); /* standby */

    LONG cnt = InterlockedIncrement(&g_BuzzCount);
    ExReleaseFastMutex(&g_I2cLock);
    if (cnt <= 10 || (cnt % 50) == 0) {
        HapLog("aw8697: rtp #%d gain=0x%x\n", cnt, (ULONG)gain);
    }
    return TRUE;
}

static void ContStartLocked(ULONG strength)
{
    /* 1. Enter CONT mode, bypass boost, active */
    AwWriteBits(AW8697_REG_SYSCTRL, (UCHAR)(~(3u << 2)), (UCHAR)(2u << 2));
    AwWriteBits(AW8697_REG_SYSCTRL, (UCHAR)(~(1u << 1)), 0u);
    AwWriteBits(AW8697_REG_SYSCTRL, (UCHAR)(~1u), 0u);

    /* 2. Preset true Mi 10 f0 = 172.4 Hz (1000000000 / (1724 * 260) = 2231 = 0x08B7) */
    AwWriteReg(AW8697_REG_F_PRE_H, 0x08u);
    AwWriteReg(AW8697_REG_F_PRE_L, 0xB7u);

    /* 3. LPF 1000Hz enabled */
    AwWriteBits(AW8697_REG_DATCTRL, (UCHAR)(~(3u << 6)), (UCHAR)(3u << 6));
    AwWriteBits(AW8697_REG_DATCTRL, (UCHAR)(~(1u << 5)), (UCHAR)(1u << 5));

    /* 4. CONT_CTRL: ZC detect ON, wait 1 period, GO signal, open playback, auto-brake ON */
    AwWriteReg(AW8697_REG_CONT_CTRL, 0x81u);

    /* 5. Mi 10 (umi) DTS CONT tuning */
    AwWriteReg(AW8697_REG_TD_H, 0xF0u);
    AwWriteReg(AW8697_REG_TD_L, 0x6Cu);
    AwWriteReg(AW8697_REG_TSET, 0x12u);
    AwWriteReg(AW8697_REG_ZC_THRSH_H, 0x08u);
    AwWriteReg(AW8697_REG_ZC_THRSH_L, 0xF8u);
    AwWriteBits(AW8697_REG_BEMF_NUM, 0xF0u, 0x03u);
    AwWriteReg(AW8697_REG_TIME_NZC, 0x23u);
    AwWriteReg(AW8697_REG_DRV_LVL, (UCHAR)strength);
    AwWriteReg(AW8697_REG_DRV_LVL_OV, (UCHAR)(strength > 50 ? strength : 50));

    /* 6. GO = 1 */
    AwWriteReg(AW8697_REG_GO, 0x01u);
}

static void ContStopLocked(void)
{
    /* 7. Stop + wait for idle + standby */
    AwWriteReg(AW8697_REG_GO, 0x00u);
    for (ULONG i = 0; i < 15; i++) {
        UCHAR st = 0;
        if (AwReadReg(AW8697_REG_GLB_STATE, &st) && (st & 0x0Fu) == 0u) break;
        SleepMs(2);
    }
    AwWriteBits(AW8697_REG_SYSCTRL, (UCHAR)(~1u), 1u);
}

/* Long vibration exactly as Xiaomi's kernel does it for umi (FF_CONSTANT -> RAM_LOOP mode): factory wave 11 (vib_effect_id_boundary + 1)
   repeated for ever from the chip's memory, boost bypassed, gain 0x80 = 1.0. Needs aw8697_haptic.bin; FALSE = use the CONT mode instead. */
static BOOLEAN LoopStartLocked(ULONG drive)
{
    if (!g_FwRamLoaded) return FALSE;
    ULONG gain = (drive * 0x80u) / 80u; /* drive 20..80 from the Windows intensity */
    if (gain > 0x80u) gain = 0x80u;
    AwWriteReg(AW8697_REG_GO, 0x00u);
    AwWriteReg(AW8697_REG_WAVSEQ1, 11u);
    AwWriteReg(AW8697_REG_WAVSEQ2, 0u);
    AwWriteReg(AW8697_REG_WAVLOOP1, 0xF0u);  /* first wave: endless */
    AwWriteReg(AW8697_REG_DATDBG, (UCHAR)gain);
    AwWriteReg(AW8697_REG_SYSCTRL, 0x40u);   /* 12 kHz, RAM mode, active, boost bypass */
    AwWriteReg(AW8697_REG_GO, 0x01u);
    return TRUE;
}

static volatile LONG g_HwnPlaying = 0; /* a vibration from Windows is running: touch taps must not cut it off */

static BOOLEAN Aw8697Buzz(ULONG durationMs, ULONG strength)
{
    if (!g_TlmmSouth || g_ChipId == 0) return FALSE;
    if (g_HwnPlaying) return TRUE;

    /* Crisp factory RAM wave 8 (8.3ms single 172Hz X-axis tick) if aw8697_haptic.bin loaded */
    if (durationMs < 35u) {
        if (g_FwRamLoaded) {
            /* Factory wave 6: 16.6 ms at full amplitude, 2.3x the energy of wave 8 (8.3 ms). Level 0x1E..0x80 like Xiaomi's kernel. */
            ULONG g = (strength == 0u || strength >= 120u) ? 0x80u : (strength * 0x80u) / 120u;
            return Aw8697PlayRam(6u, (UCHAR)(g < 0x1Eu ? 0x1Eu : g));
        }
        return Aw8697PlayRtpClick(strength > 0u ? (strength * 0x78u) / 120u : 0x78u);
    }

    if (durationMs < 8) durationMs = 8;
    if (durationMs > 2000) durationMs = 2000;
    if (strength == 0) strength = 50;
    if (strength > 127) strength = 127;

    ExAcquireFastMutex(&g_I2cLock);

    ContStartLocked(strength);
    SleepMs(durationMs);
    ContStopLocked();

    LONG cnt = InterlockedIncrement(&g_BuzzCount);
    ExReleaseFastMutex(&g_I2cLock);
    HapLog("aw8697: buzz #%d dur=%ums str=%u\n", cnt, durationMs, strength);
    return TRUE;
}

/* ---- SM8250 TSENS0 & TSENS1 Reader ---- */

static BOOLEAN ReadTsensSensor(volatile UCHAR *base, ULONG idx, LONG *outDc)
{
    if (!base) return FALSE;
    ULONG st = Rd32(base, 0x0A0u + idx * 4u);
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

/* ---- VHF HID Callbacks ---- */

static VOID EvtVhfGetFeature(PVOID Ctx, VHFOPERATIONHANDLE Op, PVOID Unused, PHID_XFER_PACKET Pkt)
{
    UNREFERENCED_PARAMETER(Ctx); UNREFERENCED_PARAMETER(Unused);
    if (Pkt->reportId == HID_RPT_TEMP && Pkt->reportBufferLen >= sizeof(HID_TEMP_FEATURE)) {
        RtlCopyMemory(Pkt->reportBuffer, &g_TempFeat, sizeof(HID_TEMP_FEATURE));
        VhfAsyncOperationComplete(Op, STATUS_SUCCESS);
    } else if (Pkt->reportId == HID_RPT_HALL && Pkt->reportBufferLen >= sizeof(HID_TEMP_FEATURE)) {
        RtlCopyMemory(Pkt->reportBuffer, &g_HallFeat, sizeof(HID_TEMP_FEATURE));
        VhfAsyncOperationComplete(Op, STATUS_SUCCESS);
    } else {
        VhfAsyncOperationComplete(Op, STATUS_INVALID_PARAMETER);
    }
}

static VOID EvtVhfSetFeature(PVOID Ctx, VHFOPERATIONHANDLE Op, PVOID Unused, PHID_XFER_PACKET Pkt)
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
    } else {
        VhfAsyncOperationComplete(Op, STATUS_INVALID_PARAMETER);
    }
}

static VOID EvtVhfGetInputReport(PVOID Ctx, VHFOPERATIONHANDLE Op, PVOID Unused, PHID_XFER_PACKET Pkt)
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
    } else {
        VhfAsyncOperationComplete(Op, STATUS_INVALID_PARAMETER);
    }
}

static VOID EvtVhfWriteReport(PVOID Ctx, VHFOPERATIONHANDLE Op, PVOID Unused, PHID_XFER_PACKET Pkt)
{
    UNREFERENCED_PARAMETER(Ctx); UNREFERENCED_PARAMETER(Unused);
    if (Pkt->reportId == HID_RPT_HAPTICS && Pkt->reportBufferLen >= sizeof(HID_HAPTICS_OUT)) {
        const HID_HAPTICS_OUT *out = (const HID_HAPTICS_OUT *)Pkt->reportBuffer;
        if (out->WaveformId != 0) {
            ULONG dur = 35u;
            if (out->WaveformId == 0x1004u) dur = 80u;
            else if (out->WaveformId == 0x1005u) dur = 150u;
            ULONG str = (out->Intensity > 0 && out->Intensity <= 100) ? ((out->Intensity * 80u) / 100u + 15u) : 50u;
            InterlockedExchange(&g_PendingStrength, (LONG)str);
            InterlockedExchange(&g_PendingBuzzMs, (LONG)dur);
            KeSetEvent(&g_WakeEvent, IO_NO_INCREMENT, FALSE);
        }
        VhfAsyncOperationComplete(Op, STATUS_SUCCESS);
    } else {
        VhfAsyncOperationComplete(Op, STATUS_INVALID_PARAMETER);
    }
}

/* ---- Vibration requested by Windows (HwNClx) ---- */

typedef struct _HWN_PLAY { ULONG OnMs, OffMs, Cycles, Drive; } HWN_PLAY;
static KSPIN_LOCK    g_HwnLock;
static HWN_PLAY      g_HwnReq;
static HWN_SETTINGS  g_HwnState;
static volatile LONG g_HwnSeq = 0;
static LONG          g_HwnDone = 0;
#define HWN_MAX_ON_MS 10000u /* nothing keeps the motor running longer than this */

/* Waits until the time is over or a newer request/stop arrives (TRUE). */
static BOOLEAN HwnWait(ULONG ms, LONG seq)
{
    ULONGLONG end = KeQueryInterruptTime() + (ULONGLONG)ms * 10000ULL;
    for (;;) {
        if (g_StopThread || g_HwnSeq != seq) return TRUE;
        ULONGLONG now = KeQueryInterruptTime();
        if (now >= end) return FALSE;
        LARGE_INTEGER t; t.QuadPart = -(LONGLONG)(end - now);
        KeWaitForSingleObject(&g_WakeEvent, Executive, KernelMode, FALSE, &t);
    }
}

static void HwnPlayPending(void)
{
    while (!g_StopThread && g_HwnDone != g_HwnSeq) {
        HWN_PLAY p; KIRQL irql;
        KeAcquireSpinLock(&g_HwnLock, &irql);
        p = g_HwnReq; g_HwnDone = g_HwnSeq;
        LONG seq = g_HwnDone;
        KeReleaseSpinLock(&g_HwnLock, irql);
        if (p.OnMs == 0 || g_ChipId == 0 || !g_TlmmSouth) continue;
        InterlockedExchange(&g_HwnPlaying, 1);
        ULONG total = 0;
        for (ULONG i = 0; i < p.Cycles && total < HWN_MAX_ON_MS; i++) {
            BOOLEAN cut = FALSE;
            if (p.OnMs < 35u) { /* too short for the motor to swing up in continuous mode */
                ULONG g = (p.Drive * 0x80u) / 80u;
                Aw8697PlayRam(6u, (UCHAR)(g < 0x1Eu ? 0x1Eu : (g > 0x80u ? 0x80u : g)));
                cut = HwnWait(p.OnMs < 17u ? 17u : p.OnMs, seq);
            } else {
                ExAcquireFastMutex(&g_I2cLock); if (!LoopStartLocked(p.Drive)) ContStartLocked(p.Drive); ExReleaseFastMutex(&g_I2cLock);
                cut = HwnWait(p.OnMs, seq);
                ExAcquireFastMutex(&g_I2cLock); ContStopLocked(); ExReleaseFastMutex(&g_I2cLock);
            }
            total += p.OnMs;
            if (cut || (i + 1 < p.Cycles && p.OffMs && HwnWait(p.OffMs, seq))) break;
        }
        InterlockedExchange(&g_HwnPlaying, 0);
        InterlockedIncrement(&g_BuzzCount);
    }
}

/* ---- Background Thread: Temp Polling + Async HID Haptics ---- */

static VOID PollWorkerThread(PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    ULONG tick = 0;
    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);
    KeSetSystemAffinityThread((KAFFINITY)0x0E); /* small cores: the bus code waits actively */

    /* Startup confirmation pulse if AW8697 probed */
    if (g_ChipId != 0) {
        SleepMs(200);
        Aw8697Buzz(40u, 50u);
    }

    while (!g_StopThread) {
        LARGE_INTEGER timeout;
        timeout.QuadPart = -1000LL * 10000LL; /* 1000 ms */
        KeWaitForSingleObject(&g_WakeEvent, Executive, KernelMode, FALSE, &timeout);
        if (g_StopThread) break;

        HwnPlayPending();
        if (g_StopThread) break;
        LONG buzzMs = InterlockedExchange(&g_PendingBuzzMs, 0);
        if (buzzMs > 0) {
            ULONG str = (ULONG)InterlockedCompareExchange(&g_PendingStrength, 50, 50);
            Aw8697Buzz((ULONG)buzzMs, str);
        }

        LONG gpuDc = 0, peakDc = 0;
        ReadSm8250Temps(&gpuDc, &peakDc);
        g_LastTemp.ReportId = HID_RPT_TEMP;
        g_LastTemp.SnsState = 2; /* Ready */
        g_LastTemp.SnsEvent = 4; /* Data Updated */
        g_LastTemp.TempCentiC = (SHORT)(peakDc * 10); /* deci-C -> centi-C */

        if (g_Vhf) {
            HID_XFER_PACKET pkt;
            pkt.reportBuffer = (PUCHAR)&g_LastTemp;
            pkt.reportBufferLen = sizeof(g_LastTemp);
            pkt.reportId = HID_RPT_TEMP;
            VhfReadReportSubmit(g_Vhf, &pkt);

            if (g_TlmmNorth) {
                UCHAR hall = ((Rd32(g_TlmmNorth, GPIO_IO(HALL_GPIO)) & 1u) == 0u) ? 1u : 0u; /* GPIO 14 active low */
                if (tick == 0 || hall != g_LastHall.Detected) {
                    g_LastHall.ReportId = HID_RPT_HALL;
                    g_LastHall.SnsState = 2;
                    g_LastHall.SnsEvent = 4;
                    g_LastHall.Detected = hall;
                    HID_XFER_PACKET hp = { (PUCHAR)&g_LastHall, sizeof(g_LastHall), HID_RPT_HALL };
                    VhfReadReportSubmit(g_Vhf, &hp);
                    HapLog("hall: gpio14 detected=%u\n", (ULONG)hall);
                }
            }
        }

        if (tick < 3 || (tick % 60) == 0) {
            HapLog("tsens: gpu=%d.%dC soc_peak=%d.%dC\n",
                   gpuDc / 10, (gpuDc >= 0 ? gpuDc : -gpuDc) % 10,
                   peakDc / 10, (peakDc >= 0 ? peakDc : -peakDc) % 10);
        }
        tick++;
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---- WDF IOCTL Handler ---- */

static VOID EvtIoDeviceControl(WDFQUEUE Queue, WDFREQUEST Request, size_t OutLen, size_t InLen, ULONG Code)
{
    UNREFERENCED_PARAMETER(Queue);
    NTSTATUS st = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR info = 0;

    if (Code == IOCTL_UMI_HAPTICS_BUZZ) {
        UMI_BUZZ_REQ *req = NULL;
        if (InLen >= sizeof(UMI_BUZZ_REQ) &&
            NT_SUCCESS(WdfRequestRetrieveInputBuffer(Request, sizeof(UMI_BUZZ_REQ), (PVOID *)&req, NULL))) {
            /* Played by the worker thread: the touch driver asks for a tap before it reports the finger, and one tap costs about 4 ms on the bit-banged bus. */
            if (g_ChipId == 0) st = STATUS_DEVICE_NOT_READY;
            else {
                InterlockedExchange(&g_PendingStrength, (LONG)(req->Strength > 127u ? 127u : req->Strength));
                InterlockedExchange(&g_PendingBuzzMs, (LONG)(req->DurationMs == 0u ? 1u : (req->DurationMs > 2000u ? 2000u : req->DurationMs)));
                KeSetEvent(&g_WakeEvent, IO_NO_INCREMENT, FALSE);
                st = STATUS_SUCCESS;
            }
        } else {
            st = STATUS_BUFFER_TOO_SMALL;
        }
    } else if (Code == IOCTL_UMI_HAPTICS_INFO) {
        UMI_HAPTICS_INFO *out = NULL;
        if (OutLen >= sizeof(UMI_HAPTICS_INFO) &&
            NT_SUCCESS(WdfRequestRetrieveOutputBuffer(Request, sizeof(UMI_HAPTICS_INFO), (PVOID *)&out, NULL))) {
            LONG gpuDc = 0, peakDc = 0;
            ReadSm8250Temps(&gpuDc, &peakDc);
            out->ChipId    = g_ChipId;
            out->GpuTempDc = gpuDc;
            out->SocPeakDc = peakDc;
            out->BuzzCount = (ULONG)g_BuzzCount;
            info = sizeof(UMI_HAPTICS_INFO);
            st = STATUS_SUCCESS;
        } else {
            st = STATUS_BUFFER_TOO_SMALL;
        }
    }
    WdfRequestCompleteWithInformation(Request, st, info);
}

static NTSTATUS HWN_EXPORT HwnInitialize(WDFDEVICE Device, PVOID Context, WDFCMRESLIST Raw, WDFCMRESLIST Trans)
{
    UNREFERENCED_PARAMETER(Context); UNREFERENCED_PARAMETER(Raw); UNREFERENCED_PARAMETER(Trans);
    PHYSICAL_ADDRESS pa;

    pa.QuadPart = (LONGLONG)TLMM_SOUTH_PHYS;
    g_TlmmSouth = (volatile UCHAR *)MmMapIoSpace(pa, TLMM_SOUTH_SIZE, MmNonCached);
    pa.QuadPart = (LONGLONG)TLMM_NORTH_PHYS;
    g_TlmmNorth = (volatile UCHAR *)MmMapIoSpace(pa, TLMM_NORTH_SIZE, MmNonCached);
    pa.QuadPart = (LONGLONG)TSENS0_PHYS;
    g_Tsens0 = (volatile UCHAR *)MmMapIoSpace(pa, TSENS_SIZE, MmNonCached);
    pa.QuadPart = (LONGLONG)TSENS1_PHYS;
    g_Tsens1 = (volatile UCHAR *)MmMapIoSpace(pa, TSENS_SIZE, MmNonCached);

    HapLog("hw: mapped tlmm_s=%u tlmm_n=%u tsens0=%u tsens1=%u\n",
           g_TlmmSouth ? 1u : 0u, g_TlmmNorth ? 1u : 0u, g_Tsens0 ? 1u : 0u, g_Tsens1 ? 1u : 0u);

    Aw8697Init();

    /* Create VHF HID device */
    VHF_CONFIG cfg;
    VHF_CONFIG_INIT(&cfg, WdfDeviceWdmGetDeviceObject(Device), sizeof(g_HidDesc), (PUCHAR)g_HidDesc);
    cfg.VendorID  = 0x2717; /* Xiaomi */
    cfg.ProductID = 0x8697; /* AW8697 + TSENS */
    cfg.VersionNumber = 0x0100;
    cfg.EvtVhfAsyncOperationGetFeature     = EvtVhfGetFeature;
    cfg.EvtVhfAsyncOperationSetFeature     = EvtVhfSetFeature;
    cfg.EvtVhfAsyncOperationGetInputReport = EvtVhfGetInputReport;
    cfg.EvtVhfAsyncOperationWriteReport    = EvtVhfWriteReport;

    NTSTATUS st = VhfCreate(&cfg, &g_Vhf);
    if (NT_SUCCESS(st)) {
        st = VhfStart(g_Vhf);
        HapLog("vhf: started st=0x%x\n", (ULONG)st);
    } else {
        HapLog("vhf: VhfCreate failed st=0x%x\n", (ULONG)st);
    }

    g_StopThread = FALSE;
    HANDLE hThread = NULL;
    if (NT_SUCCESS(PsCreateSystemThread(&hThread, THREAD_ALL_ACCESS, NULL, NULL, NULL, PollWorkerThread, NULL))) {
        ObReferenceObjectByHandle(hThread, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&g_PollThread, NULL);
        ZwClose(hThread);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS HWN_EXPORT HwnUninitialize(WDFDEVICE Device, PVOID Context)
{
    UNREFERENCED_PARAMETER(Device); UNREFERENCED_PARAMETER(Context);
    g_StopThread = TRUE;
    KeSetEvent(&g_WakeEvent, IO_NO_INCREMENT, FALSE);
    if (g_PollThread) {
        KeWaitForSingleObject(g_PollThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(g_PollThread);
        g_PollThread = NULL;
    }
    if (g_Vhf) {
        VhfDelete(g_Vhf, TRUE);
        g_Vhf = NULL;
    }
    if (g_TlmmSouth) { MmUnmapIoSpace((PVOID)g_TlmmSouth, TLMM_SOUTH_SIZE); g_TlmmSouth = NULL; }
    if (g_TlmmNorth) { MmUnmapIoSpace((PVOID)g_TlmmNorth, TLMM_NORTH_SIZE); g_TlmmNorth = NULL; }
    if (g_Tsens0)    { MmUnmapIoSpace((PVOID)g_Tsens0, TSENS_SIZE); g_Tsens0 = NULL; }
    if (g_Tsens1)    { MmUnmapIoSpace((PVOID)g_Tsens1, TSENS_SIZE); g_Tsens1 = NULL; }
    if (g_LogHandle) { ZwClose(g_LogHandle); g_LogHandle = NULL; }
    return STATUS_SUCCESS;
}

static NTSTATUS HWN_EXPORT HwnQueryInfo(PVOID Context, PCLIENT_DEVICE_INFORMATION Info)
{
    UNREFERENCED_PARAMETER(Context);
    Info->Version = HWN_DEVICE_INFORMATION_VERSION;
    Info->Size = sizeof(*Info);
    Info->TotalHwNs = 1;
    return STATUS_SUCCESS;
}

static NTSTATUS HWN_EXPORT HwnStart(PVOID Context) { UNREFERENCED_PARAMETER(Context); return STATUS_SUCCESS; }

static NTSTATUS HWN_EXPORT HwnStop(PVOID Context)
{
    KIRQL irql;
    UNREFERENCED_PARAMETER(Context);
    KeAcquireSpinLock(&g_HwnLock, &irql);
    RtlZeroMemory(&g_HwnReq, sizeof(g_HwnReq)); g_HwnSeq++;
    KeReleaseSpinLock(&g_HwnLock, irql);
    KeSetEvent(&g_WakeEvent, IO_NO_INCREMENT, FALSE);
    return STATUS_SUCCESS;
}

static NTSTATUS HWN_EXPORT HwnSetState(PVOID Context, PVOID Buffer, ULONG Length, PULONG Written)
{
    UNREFERENCED_PARAMETER(Context);
    *Written = 0;
    if (!Buffer || Length < HWN_HEADER_SIZE + HWN_SETTINGS_SIZE) return STATUS_INVALID_PARAMETER;
    PHWN_HEADER h = (PHWN_HEADER)Buffer;
    if (h->HwNRequests == 0 || h->HwNRequests > (Length - HWN_HEADER_SIZE) / HWN_SETTINGS_SIZE) return STATUS_INVALID_PARAMETER;
    for (ULONG i = 0; i < h->HwNRequests; i++) {
        HWN_SETTINGS n = h->HwNSettingsInfo[i];
        if (n.HwNId != 0 || (ULONG)n.OffOnBlink >= HWN_TOTAL_STATES) return STATUS_INVALID_PARAMETER;
        ULONG level = n.HwNSettings[HWN_INTENSITY], period = n.HwNSettings[HWN_PERIOD], duty = n.HwNSettings[HWN_DUTY_CYCLE], count = n.HwNSettings[HWN_CYCLE_COUNT];
        HWN_PLAY p = { 0, 0, 0, 0 };
        if (level == 0 || level > 100u) level = 100u;
        p.Drive = 20u + (level * 60u) / 100u; /* 20..80 of 127 */
        if (n.OffOnBlink == HWN_ON) {
            p.OnMs = HWN_MAX_ON_MS; p.Cycles = 1;
        } else if (n.OffOnBlink == HWN_BLINK) {
            if (period > 60000u) period = 60000u;
            if (duty == 0 || duty > 100u) duty = 100u;
            p.OnMs = (period * duty) / 100u; p.OffMs = period - p.OnMs;
            if (p.OnMs > HWN_MAX_ON_MS) p.OnMs = HWN_MAX_ON_MS;
            p.Cycles = count ? (count > 1000u ? 1000u : count) : 1u;
        }
        KIRQL irql;
        KeAcquireSpinLock(&g_HwnLock, &irql);
        g_HwnReq = p; g_HwnState = n; g_HwnState.HwNType = HWN_VIBRATOR;
        LONG seq = ++g_HwnSeq;
        KeReleaseSpinLock(&g_HwnLock, irql);
        KeSetEvent(&g_WakeEvent, IO_NO_INCREMENT, FALSE);
        if (seq <= 40) HapLog("hwn: #%d state=%u level=%u period=%u duty=%u count=%u\n", seq, (ULONG)n.OffOnBlink, n.HwNSettings[HWN_INTENSITY], n.HwNSettings[HWN_PERIOD], n.HwNSettings[HWN_DUTY_CYCLE], n.HwNSettings[HWN_CYCLE_COUNT]);
    }
    *Written = Length;
    return STATUS_SUCCESS;
}

static NTSTATUS HWN_EXPORT HwnGetState(PVOID Context, PVOID Out, ULONG OutLength, PVOID In, ULONG InLength, PULONG Read)
{
    UNREFERENCED_PARAMETER(Context); UNREFERENCED_PARAMETER(In); UNREFERENCED_PARAMETER(InLength);
    *Read = 0;
    if (!Out || OutLength < HWN_HEADER_SIZE + HWN_SETTINGS_SIZE) return STATUS_BUFFER_TOO_SMALL;
    PHWN_HEADER h = (PHWN_HEADER)Out;
    HWN_SETTINGS n; KIRQL irql;
    KeAcquireSpinLock(&g_HwnLock, &irql);
    n = g_HwnState;
    KeReleaseSpinLock(&g_HwnLock, irql);
    n.HwNSettings[HWN_CYCLE_GRANULARITY] = 1u;
    n.HwNSettings[HWN_CURRENT_MTE_RESERVED] = HWN_CURRENT_MTE_NOT_SUPPORTED;
    h->HwNPayloadSize = (ULONG)(HWN_HEADER_SIZE + HWN_SETTINGS_SIZE);
    h->HwNPayloadVersion = 1;
    h->HwNRequests = 1;
    h->HwNSettingsInfo[0] = n;
    *Read = h->HwNPayloadSize;
    return STATUS_SUCCESS;
}

/* \\.\UmiHaptics (used by the touch driver) has its own control device: the class extension owns the queue of the vibrator device. */
static WDFDEVICE g_Control = NULL;

static void CreateControlDevice(WDFDRIVER Driver)
{
    DECLARE_CONST_UNICODE_STRING(name, L"\\Device\\UmiHapticsCtl");
    DECLARE_CONST_UNICODE_STRING(link, L"\\DosDevices\\UmiHaptics");
    DECLARE_CONST_UNICODE_STRING(sddl, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)");
    if (g_Control) return;
    PWDFDEVICE_INIT init = WdfControlDeviceInitAllocate(Driver, &sddl);
    if (!init) return;
    WDFDEVICE dev = NULL;
    WDF_IO_QUEUE_CONFIG q;
    NTSTATUS st = WdfDeviceInitAssignName(init, &name);
    if (NT_SUCCESS(st)) st = WdfDeviceCreate(&init, WDF_NO_OBJECT_ATTRIBUTES, &dev);
    if (!NT_SUCCESS(st)) { if (init) WdfDeviceInitFree(init); HapLog("control device failed 0x%x\n", (ULONG)st); return; }
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&q, WdfIoQueueDispatchSequential);
    q.EvtIoDeviceControl = EvtIoDeviceControl;
    st = WdfDeviceCreateSymbolicLink(dev, &link);
    if (NT_SUCCESS(st)) st = WdfIoQueueCreate(dev, &q, WDF_NO_OBJECT_ATTRIBUTES, NULL);
    if (!NT_SUCCESS(st)) { WdfObjectDelete(dev); HapLog("control device failed 0x%x\n", (ULONG)st); return; }
    WdfControlFinishInitializing(dev);
    g_Control = dev;
}

static VOID EvtDeviceCleanup(WDFOBJECT Device)
{
    UNREFERENCED_PARAMETER(Device);
    if (g_Control) { WdfObjectDelete(g_Control); g_Control = NULL; } /* otherwise the driver could not unload */
}

static NTSTATUS EvtDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT DeviceInit)
{
    WDF_OBJECT_ATTRIBUTES attr;
    WDFDEVICE device;
    NTSTATUS st = HwNProcessAddDevicePreDeviceCreate(Driver, DeviceInit, &attr);
    if (!NT_SUCCESS(st)) { HapLog("hwn: pre-create 0x%x\n", (ULONG)st); return st; }
    st = WdfDeviceCreate(&DeviceInit, &attr, &device);
    if (!NT_SUCCESS(st)) { HapLog("hwn: create 0x%x\n", (ULONG)st); return st; }
    st = HwNProcessAddDevicePostDeviceCreate(Driver, device, (LPGUID)&HWN_DEVINTERFACE_VIBRATOR);
    HapLog("hwn: vibrator registered 0x%x\n", (ULONG)st);
    if (!NT_SUCCESS(st)) return st;
    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = device;
    attr.EvtCleanupCallback = EvtDeviceCleanup;
    WDFOBJECT watcher;
    (void)WdfObjectCreate(&attr, &watcher);
    CreateControlDevice(Driver);
    return STATUS_SUCCESS;
}

static VOID EvtDriverUnload(WDFDRIVER Driver)
{
    (void)HwNUnregisterClient(Driver);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    ExInitializeFastMutex(&g_I2cLock);
    KeInitializeSpinLock(&g_HwnLock);
    KeInitializeEvent(&g_WakeEvent, SynchronizationEvent, FALSE);
    HapLogInit();
    HapLog("umi-haptics: DriverEntry\n");

    WDF_DRIVER_CONFIG cfg;
    WDFDRIVER driver;
    WDF_DRIVER_CONFIG_INIT(&cfg, EvtDeviceAdd);
    cfg.EvtDriverUnload = EvtDriverUnload;
    NTSTATUS st = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &cfg, &driver);
    if (!NT_SUCCESS(st)) return st;

    HWN_CLIENT_REGISTRATION_PACKET reg;
    RtlZeroMemory(&reg, sizeof(reg));
    reg.Version = HWN_CLIENT_VERSION;
    reg.Size = sizeof(reg);
    reg.DeviceContextSize = sizeof(ULONG_PTR);
    reg.ClientInitializeDevice = HwnInitialize;
    reg.ClientUnInitializeDevice = HwnUninitialize;
    reg.ClientQueryDeviceInformation = HwnQueryInfo;
    reg.ClientStartDevice = HwnStart;
    reg.ClientStopDevice = HwnStop;
    reg.ClientSetHwNState = HwnSetState;
    reg.ClientGetHwNState = HwnGetState;
    st = HwNRegisterClient(driver, &reg, RegistryPath);
    HapLog("hwn: register 0x%x\n", (ULONG)st);
    return st;
}
