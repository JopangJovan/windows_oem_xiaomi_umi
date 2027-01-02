/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * Xiaomi Mi 10 (UMI / SM8250) Native Windows 11 KMDF Battery Miniclass Driver
 *
 * Reads PM8150B Gen4 Fuel Gauge (SPMI slave 2, 0x4000/0x4100/0x4200) and
 * manages PM8150B SMB5 Charger replug/APSD/ICL (SPMI slave 2, 0x1000/0x1300/0x1500/0x1600)
 * through Qualcomm's SPMI bus driver (qcspmi); no direct access to the SPMI registers. JEITA & voltage safety remain
 * hardware-owned.
 */
#define INITGUID
#include <ntddk.h>
#include <ntstrsafe.h>
#include <wdf.h>
#include <batclass.h>
#include "chargeguard.h"

/* Requests of qcspmi, the same ones qcpmic uses. Address = (sid << 16) | (periph << 8) | reg. */
#define SPMI_TARGET_NAME        L"\\Device\\Spmi\\SUPERUSER"
#define IOCTL_SPMI_READ         0x85B5240Cu /* in: SPMI_REQ (12 bytes); out: data */
#define IOCTL_SPMI_WRITE        0x85B52410u /* in: SPMI_REQ (12 bytes) + data */
#define IOCTL_SPMI_WRITE_MASKED 0x85B52414u /* in: SPMI_REQ with Length 1, value, mask; out: 1 byte, REQUIRED */

typedef struct _SPMI_REQ {
    ULONG Priority;
    ULONG Address;
    ULONG Length;
    UCHAR Data[4];
} SPMI_REQ;

#define SPMI_NO_APID 0xFFFFu

/* PM8150B (SPMI Slave ID 2) PPIDs = (sid << 8) | (periph >> 8) */
#define PPID_PM8150B_CHG    0x210u /* 0x1000: SMB5 CHGR */
#define PPID_PM8150B_DCDC   0x211u /* 0x1100: SMB5 DCDC / OTG */
#define PPID_PM8150B_USBIN  0x213u /* 0x1300: SMB5 USBIN */
#define PPID_PM8150B_DCIN   0x214u /* 0x1400: SMB5 DCIN (on the Mi 10: "wireless power present") */
#define PPID_PM8150B_TYPEC  0x215u /* 0x1500: SMB5 TYPEC */
#define PPID_PM8150B_MISC   0x216u /* 0x1600: SMB5 MISC (WDOG/AICL) */
#define PPID_PM8150B_PDPHY  0x217u /* 0x1700: SMB5 USB_PDPHY */
#define PPID_PM8150B_GPIO12 0x2CBu /* 0xCB00: PM8150B GPIO12 (umi ext_5v_boost / otg_vbus_boost) */
#define PPID_PM8150B_FG_SOC 0x240u /* 0x4000: FG SOC */
#define PPID_PM8150B_FG_BAT 0x241u /* 0x4100: FG BATT_INFO */
#define PPID_PM8150B_FG_ADC 0x242u /* 0x4200: FG RR_ADC */

/* FG register offsets */
#define REG_FG_MONOTONIC_SOC 0x09u /* 2 bytes */
#define REG_FG_BATT_VOLTAGE  0xA0u /* 2 bytes, 122.070 uV/LSB */
#define REG_FG_BATT_CURRENT  0xA2u /* 2 bytes signed, 488.281 uA/LSB */
#define REG_FG_ADC_BATT_TEMP 0x88u /* 2 bytes */

/* SMB5 CHGR (0x1000) offsets */
#define REG_CHG_STATUS_1   0x06u /* bits[2:0] charger_status */
#define REG_CHG_STATUS_2   0x07u /* bit 5 = VBATT_GTET_INHIBIT */
#define REG_CHG_ENABLE_CMD 0x42u /* bit 0 = CHARGING_ENABLE_CMD_BIT */
#define REG_CHG_PAUSE_CMD  0x43u /* bit 0 = CHARGING_PAUSE_CMD_BIT */
#define REG_CHG_STATUS_7   0x0Du /* battery temperature limits (JEITA) reached */
#define REG_CHG_FCC_CFG    0x61u /* fast charge current, 50 mA units */
#define REG_CHG_FV_CFG     0x70u /* float voltage, 3600 mV + 10 mV units */
#define REG_CHG_ITERM_HI_MSB 0x67u /* ADC termination current, big endian */
#define REG_CHG_SAFETY_TIMER 0xA2u
#define REG_MISC_WD_PET      0x43u

/* SMB5 DCDC / OTG (0x1100) offsets */
#define REG_DCDC_POWER_PATH   0x0Bu /* POWER_PATH_STATUS */
#define REG_DCDC_CMD_OTG      0x40u /* bit 0 = OTG_EN */
#define REG_DCDC_OTG_ILIM_CFG 0x52u /* bits[2:0]: 0=500mA, 1=1000mA, 2=1500mA */
#define REG_DCDC_OTG_CFG      0x53u /* bit 1 = OTG_EN_SRC_CFG_BIT (0=SW CMD_OTG, 1=HW) */

/* SMB5 USBIN (0x1300) offsets */
#define REG_USBIN_APSD_STATUS   0x07u /* bit 0 = APSD_DTC_STATUS_DONE */
#define REG_USBIN_APSD_RESULT   0x08u /* bits[6:0] charger type */
#define REG_USBIN_INT_RT_STS    0x10u /* bit 4 = USBIN_PLUGIN_RT_STS */
#define REG_USBIN_ALLOW_OVR     0x44u /* voltage of the contract: 0=none, 1=force 5V, 2=force 9V (Android, for USB-PD) */
#define REG_USBIN_CMD_IL        0x40u /* bit 0 = USBIN_SUSPEND_BIT */
#define REG_USBIN_CMD_APSD      0x41u /* bit 0 = APSD_RERUN_BIT */
#define REG_USBIN_CMD_ICL_OVR   0x42u /* bit 0 = ICL_OVERRIDE_BIT */
#define REG_USBIN_TYPEC_CFG     0x58u /* bit 7 = BC1P2_START_ON_CC */
#define REG_USBIN_ADAPTER_ALLOW 0x60u /* 0=5V, 7=5V_OR_9V_TO_12V (Android), 0xC=5V_TO_12V */
#define REG_USBIN_OPT1_CFG      0x62u /* bit 3 = BC1P2_SRC_DETECT_BIT */
#define REG_USBIN_LOAD_CFG      0x65u /* bit 4 = ICL_OVERRIDE_AFTER_APSD */
#define REG_USBIN_ICL_OPT       0x66u /* bit 0 = USBIN_MODE_CHG_BIT */
#define REG_USBIN_ICL_CFG       0x70u /* 50 mA / LSB */
#define REG_USBIN_AICL_OPT      0x80u /* bits 7,4,3,2 */

/* SMB5 DCIN (0x1400) offsets */
#define REG_DCIN_INT_RT_STS 0x10u /* bit 6 = DCIN_PON: the wireless receiver delivers power */

/* SMB5 TYPEC (0x1500) offsets */
#define REG_TYPEC_SNK_STATUS  0x06u /* TYPE_C_SNK_STATUS */
#define REG_TYPEC_SRC_STATUS  0x08u /* TYPE_C_SRC_STATUS (bit3=SRC_RD_OPEN, bit2=SRC_RD_RA_VCONN) */
#define REG_TYPEC_MISC_STATUS 0x0Bu /* bit6=SNK_SRC_MODE (1=SRC), bit1=CC_ORIENTATION, bit0=CC_ATTACHED */
#define REG_TYPEC_MODE_CFG    0x44u /* bit 4=EN_TRY_SNK, bit 2=EN_SRC_ONLY, bit 1=EN_SNK_ONLY, bit 0=DISABLE */
#define REG_TYPEC_VCONN_CTRL  0x46u /* bit2=ORIENTATION, bit1=EN_VALUE, bit0=EN_SRC (SW) */

/* SMB5 MISC (0x1600) offsets */
#define REG_MISC_WD_CFG       0x51u /* bits 7,6,1 */
#define REG_MISC_SNARL_WD_CFG 0x53u /* 0 = disable */
#define REG_MISC_AICL_RERUN   0x61u /* bits[1:0] */

/* PM8150B USB_PDPHY (0x1700) offsets */
#define REG_PDPHY_INT_RT_STS      0x10u
#define REG_PDPHY_INT_LATCHED_CLR 0x14u
#define REG_PDPHY_INT_EN_SET      0x15u
#define REG_PDPHY_INT_LATCHED_STS 0x18u
#define REG_PDPHY_MSG_CONFIG      0x40u /* bits[1:0]=rev (1=PD2.0), bit2=PR, bit3=DR */
#define REG_PDPHY_TX_SIZE         0x42u /* (hdr+data)-1 */
#define REG_PDPHY_TX_CONTROL      0x44u /* [6:5]=retries, [4:2]=frame, bit1=sig, bit0=send */
#define REG_PDPHY_EN_CONTROL      0x46u /* bit0=enable */
#define REG_PDPHY_RX_SIZE         0x48u /* real_size = reg + 1 */
#define REG_PDPHY_RX_STATUS       0x4Au /* [2:0]=frame type (0=SOP) */
#define REG_PDPHY_RX_ACK          0x4Bu /* bit0=RX_BUFFER_TOKEN */
#define REG_PDPHY_FRAME_FILTER    0x4Cu /* bit5=HARD_RESET, bit0=SOP */
#define REG_PDPHY_TX_BUFFER_HDR   0x60u /* 2 bytes */
#define REG_PDPHY_TX_BUFFER_DATA  0x62u /* up to 28 bytes */
#define REG_PDPHY_RX_BUFFER       0x80u /* up to 30 bytes */

#define PDPHY_IRQ_SIG_RX         (1u << 1)
#define PDPHY_IRQ_MSG_TX         (1u << 2)
#define PDPHY_IRQ_MSG_RX         (1u << 3)
#define PDPHY_IRQ_MSG_TX_FAIL    (1u << 4)
#define PDPHY_IRQ_MSG_TX_DISCARD (1u << 5)

/* Xiaomi Mi 10 (BM4N) battery design specs */
#define UMI_DESIGN_MWH     18300u
#define UMI_ALERT_CRIT_MWH 915u  /* 5% */
#define UMI_ALERT_LOW_MWH  1830u /* 10% */
#define UMI_POLL_MS        1000u
#define UMI_UNPLUG_HOLD    (10ull * 10 * 1000 * 1000) /* 10 s in 100 ns units */

typedef struct _UMI_BATT_SAMPLE {
    BOOLEAN Valid;
    ULONG SocPercent;
    ULONG VoltageMv;
    LONG CurrentMa;
    LONG RateMw;
    ULONG TempTenthK;
    ULONG PowerState;
    ULONG CapacityMwh;
    BOOLEAN UsbOnline;
    UCHAR ChgStat1;
    UCHAR ChgStat2;
    UCHAR CapRaw0;
    UCHAR CapRaw1;
    USHORT RawTemp;
    ULONGLONG Timestamp100ns;
} UMI_BATT_SAMPLE;

typedef struct _BATT_CTX {
    WDFDEVICE Device;
    WDFTIMER Timer;
    PVOID ClassData;
    volatile LONG Running;

    PVOID SystemRequired;
    USHORT WrChg;
    USHORT WrDcdc;
    USHORT WrUsbin;
    USHORT WrTypec;
    USHORT WrMisc;
    USHORT WrPdphy;
    USHORT WrGpio12;

    USHORT ApidFgSoc;
    USHORT ApidFgBat;
    USHORT ApidFgAdc;
    USHORT ApidChg;
    USHORT ApidDcdc;
    USHORT ApidUsbin;
    USHORT ApidTypec;
    USHORT ApidMisc;
    USHORT ApidPdphy;
    USHORT ApidGpio12;

    KMUTEX Lock;
    UMI_BATT_SAMPLE Sample;
    BOOLEAN PrevUsbOnline;
    ULONGLONG OnlineAt; /* last poll with external power, and what was reported then */
    ULONG OnlineState;
    BOOLEAN PrevOtgOn;
    BOOLEAN ApsdConfigured;
    BOOLEAN PdAttempted;
    BOOLEAN PdActive;
    UCHAR PdTries;
    UCHAR ApsdTries; /* detection runs started for this plug-in */
    UCHAR ApsdWait;  /* polls left until the running detection is started again */
    UCHAR WlsStep;   /* wireless: 0 = off, else input current / 50 mA */
    BOOLEAN WlsDone;
    UCHAR WlsBad;
    UCHAR LastPort[3];
    struct guard Guard;
    unsigned ChargeHold; /* last logged */
    ULONG PlugTicks;
    ULONG PdVoltageMv;
    ULONG PdCurrentMa;
    UCHAR PdMsgId;

    BOOLEAN NotifyEnabled;
    BATTERY_NOTIFY Notify;
    ULONG Ticks;
} BATT_CTX, *PBATT_CTX;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(BATT_CTX, GetBattCtx);

/* ---- Simple Passive-Level File Logger ---- */
static KMUTEX g_log_lock;
static BOOLEAN g_log_ready = FALSE;

static void BattLogInit(void)
{
    KeInitializeMutex(&g_log_lock, 0);
    UNICODE_STRING path;
    RtlInitUnicodeString(&path, L"\\SystemRoot\\Temp\\qcbattmngr8250.log");
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    HANDLE fh = NULL;
    IO_STATUS_BLOCK iosb;
    if (NT_SUCCESS(ZwCreateFile(&fh, GENERIC_WRITE | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OVERWRITE_IF,
                                FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH, NULL, 0))) {
        ZwClose(fh);
        g_log_ready = TRUE;
    }
}

static void BattLog(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    NTSTATUS st = RtlStringCbVPrintfA(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (!NT_SUCCESS(st))
        return;
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, "%s", buf);
    if (g_log_ready && KeGetCurrentIrql() == PASSIVE_LEVEL) {
        SIZE_T len = 0;
        while (buf[len] && len < sizeof(buf))
            len++;
        KeWaitForSingleObject(&g_log_lock, Executive, KernelMode, FALSE, NULL);
        UNICODE_STRING path;
        RtlInitUnicodeString(&path, L"\\SystemRoot\\Temp\\qcbattmngr8250.log");
        OBJECT_ATTRIBUTES oa;
        InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        HANDLE fh = NULL;
        IO_STATUS_BLOCK iosb;
        if (NT_SUCCESS(ZwCreateFile(&fh, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN_IF,
                                    FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH, NULL, 0))) {
            ZwWriteFile(fh, NULL, NULL, NULL, &iosb, buf, (ULONG)len, NULL, NULL);
            ZwClose(fh);
        }
        KeReleaseMutex(&g_log_lock, FALSE);
    }
}

/* ---- PMIC registers through qcspmi ----
 * A peripheral is named by its PPID; the Wr* members hold the PPID as well (0 = do not write). PASSIVE_LEVEL. */
static WDFIOTARGET g_Spmi;

static NTSTATUS SpmiSend(ULONG code, SPMI_REQ *req, ULONG req_len, UCHAR *out, ULONG out_len)
{
    if (!g_Spmi)
        return STATUS_DEVICE_NOT_READY;
    WDF_MEMORY_DESCRIPTOR in_md, out_md;
    WDF_REQUEST_SEND_OPTIONS opt;
    ULONG_PTR done = 0;
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&in_md, req, req_len);
    if (out)
        WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&out_md, out, out_len);
    WDF_REQUEST_SEND_OPTIONS_INIT(&opt, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&opt, WDF_REL_TIMEOUT_IN_MS(500));
    NTSTATUS st = STATUS_IO_DEVICE_ERROR;
    for (int tries = 0; tries < 3; tries++) { /* the arbiter can drop a transaction when the bus is busy */
        st = WdfIoTargetSendIoctlSynchronously(g_Spmi, NULL, code, &in_md, out ? &out_md : NULL, &opt, &done);
        if (NT_SUCCESS(st) && out && done != out_len)
            st = STATUS_IO_DEVICE_ERROR;
        if (st != STATUS_UNSUCCESSFUL)
            break;
    }
    return st;
}

static __inline ULONG SpmiAddress(USHORT ppid, UCHAR reg)
{
    return ((ULONG)ppid << 8) | reg;
}

/* 1..4 bytes in one bus transaction */
static NTSTATUS SpmiReadBurst(PBATT_CTX c, USHORT ppid, UCHAR reg, UCHAR *out, ULONG count)
{
    UNREFERENCED_PARAMETER(c);
    if (ppid == SPMI_NO_APID || count == 0 || count > 4)
        return STATUS_DEVICE_NOT_READY;
    UCHAR data[4] = {0, 0, 0, 0};
    SPMI_REQ req = {0, SpmiAddress(ppid, reg), count, {0, 0, 0, 0}};
    NTSTATUS st = SpmiSend(IOCTL_SPMI_READ, &req, FIELD_OFFSET(SPMI_REQ, Data), data, count);
    if (NT_SUCCESS(st))
        RtlCopyMemory(out, data, count);
    return st;
}

static NTSTATUS SpmiReadByte(PBATT_CTX c, USHORT ppid, UCHAR reg, UCHAR *out)
{
    return SpmiReadBurst(c, ppid, reg, out, 1);
}

static NTSTATUS SpmiReadBytes(PBATT_CTX c, USHORT ppid, UCHAR reg, UCHAR *out, ULONG len)
{
    ULONG off = 0;
    while (off < len) {
        ULONG chunk = (len - off > 4u) ? 4u : (len - off);
        NTSTATUS st = SpmiReadBurst(c, ppid, (UCHAR)(reg + off), out + off, chunk);
        if (!NT_SUCCESS(st))
            return st;
        off += chunk;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS SpmiWriteByte(USHORT ppid, UCHAR reg, UCHAR val)
{
    if (!ppid)
        return STATUS_DEVICE_NOT_READY;
    SPMI_REQ req = {0, SpmiAddress(ppid, reg), 1, {val, 0, 0, 0}};
    return SpmiSend(IOCTL_SPMI_WRITE, &req, FIELD_OFFSET(SPMI_REQ, Data) + 1, NULL, 0);
}

static NTSTATUS SpmiUpdateBits(PBATT_CTX c, USHORT ppid, USHORT wr, UCHAR reg, UCHAR mask, UCHAR val)
{
    UCHAR cur = 0;
    if (!wr)
        return STATUS_DEVICE_NOT_READY;
    NTSTATUS st = SpmiReadByte(c, ppid, reg, &cur);
    if (!NT_SUCCESS(st))
        return st;
    if ((UCHAR)((cur & ~mask) | (val & mask)) == cur)
        return STATUS_SUCCESS;
    SPMI_REQ req = {0, SpmiAddress(wr, reg), 1, {(UCHAR)(val & mask), mask, 0, 0}};
    /* qcspmi returns the written byte and does not check for a missing buffer: without one it writes to address 0
     * (bugcheck 0xD1). */
    return SpmiSend(IOCTL_SPMI_WRITE_MASKED, &req, FIELD_OFFSET(SPMI_REQ, Data) + 2, &cur, 1);
}

static void SpmiClose(void)
{
    WDFIOTARGET t = g_Spmi;
    g_Spmi = NULL;
    if (t)
        WdfObjectDelete(t);
}

static NTSTATUS SpmiOpen(PBATT_CTX c)
{
    WDF_OBJECT_ATTRIBUTES a;
    WDF_IO_TARGET_OPEN_PARAMS p;
    WDFIOTARGET t = NULL;
    UNICODE_STRING name;
    WDF_OBJECT_ATTRIBUTES_INIT(&a);
    a.ParentObject = c->Device;
    NTSTATUS st = WdfIoTargetCreate(c->Device, &a, &t);
    if (!NT_SUCCESS(st))
        return st;
    RtlInitUnicodeString(&name, SPMI_TARGET_NAME);
    WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(&p, &name, FILE_GENERIC_READ | FILE_GENERIC_WRITE);
    p.ShareAccess = FILE_SHARE_READ | FILE_SHARE_WRITE;
    st = WdfIoTargetOpen(t, &p);
    if (!NT_SUCCESS(st)) {
        WdfObjectDelete(t);
        return st;
    }
    g_Spmi = t;
    return STATUS_SUCCESS;
}

/* Safe subset of qcom_pm8150b_charger.c smb5_init_seq: Sink-only Type-C, disable OTG & wdog, enable AICL */
static void Smb5InitHw(PBATT_CTX c)
{
    if (c->WrDcdc) {
        SpmiUpdateBits(c, c->ApidDcdc, c->WrDcdc, REG_DCDC_OTG_ILIM_CFG, 0x07, 0x02); /* 1500mA OTG VBUS limit */
        SpmiUpdateBits(c, c->ApidDcdc, c->WrDcdc, REG_DCDC_OTG_CFG, 0x02,
                       0x00); /* SW CMD_OTG control (matches Linux qcom_usb_vbus) */
        SpmiUpdateBits(c, c->ApidDcdc, c->WrDcdc, REG_DCDC_CMD_OTG, 0x01,
                       0x00); /* start with OTG off until Rd detected */
    }
    if (c->WrUsbin) {
        if (!c->Guard.port_hot)
            SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_CMD_IL, 0x01, 0x00);      /* clear USBIN_SUSPEND */
        SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_TYPEC_CFG, 0x80, 0x00);   /* clear BC1P2_START_ON_CC */
        SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_OPT1_CFG, 0x08, 0x08);    /* BC1P2_SRC_DETECT */
        SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_ICL_OPT, 0x01, 0x01);     /* USBIN_MODE_CHG */
        SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_CMD_ICL_OVR, 0x01, 0x00); /* clear ICL_OVERRIDE */
        SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_LOAD_CFG, 0x10, 0x00);    /* clear ICL_OVR_AFTER_APSD */
        SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_AICL_OPT, 0x9C,
                       0x1C); /* AICL_EN + periodic, no suspend on collapse (Mi 10 device tree) */
    }
    if (c->WrMisc) {
        SpmiUpdateBits(c, c->ApidMisc, c->WrMisc, REG_MISC_AICL_RERUN, 0x03, 0x00);
        /* As Android: if nobody pets it for 64 + 8 s (Windows hung or stopped), the charger stops charging */
        SpmiWriteByte(c->WrMisc, REG_MISC_SNARL_WD_CFG, 0xFB);
        SpmiUpdateBits(c, c->ApidMisc, c->WrMisc, REG_MISC_WD_CFG, 0xC2, 0x42);
        SpmiWriteByte(c->WrMisc, REG_MISC_WD_PET, 0x01);
    }
    if (c->WrTypec) {
        /* Enable Dual-Role Port (Try.SNK): Sink for chargers/PCs, Source+5V OTG boost for USB devices */
        SpmiUpdateBits(c, c->ApidTypec, c->WrTypec, REG_TYPEC_MODE_CFG, 0x1F, 0x10);
    }
    if (c->WrChg) {
        SpmiWriteByte(c->WrChg, REG_CHG_SAFETY_TIMER, 0x03);  /* 1536 min */
        SpmiWriteByte(c->WrChg, REG_CHG_ITERM_HI_MSB, 0xFD);  /* full at 220 mA: -220 * 32767 / 10000 */
        SpmiWriteByte(c->WrChg, REG_CHG_ITERM_HI_MSB + 1, 0x30);
        /* Off until the first reading passes charge_guard() */
        SpmiUpdateBits(c, c->ApidChg, c->WrChg, REG_CHG_ENABLE_CMD, 0x01, 0x00);
    }
    UCHAR tc_snk = 0, tc_mode = 0, ppath = 0, usbin_il = 0;
    SpmiReadByte(c, c->ApidTypec, REG_TYPEC_SNK_STATUS, &tc_snk);
    SpmiReadByte(c, c->ApidTypec, REG_TYPEC_MODE_CFG, &tc_mode);
    SpmiReadByte(c, c->ApidDcdc, REG_DCDC_POWER_PATH, &ppath);
    SpmiReadByte(c, c->ApidUsbin, REG_USBIN_CMD_IL, &usbin_il);
    BattLog("smb5: init done tc_mode=0x%02x tc_snk=0x%02x ppath=0x%02x il=0x%02x\n", tc_mode, tc_snk, ppath, usbin_il);
}

/* Called when USB is plugged in to ensure APSD + ICL are configured after replug */
static void Smb5ConfigurePluggedInLocked(PBATT_CTX c)
{
    if (!c->WrUsbin)
        return;
    /* Always ensure USBIN is not suspended */
    if (!c->Guard.port_hot)
        SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_CMD_IL, 0x01, 0x00);

    UCHAR apsd_st = 0, apsd_res = 0;
    if (!NT_SUCCESS(SpmiReadByte(c, c->ApidUsbin, REG_USBIN_APSD_STATUS, &apsd_st)))
        return;
    if (!(apsd_st & 0x01u)) {
        /* Not done yet. A new run stops the one in progress, so give each run five polls, and stop after three runs. */
        if (c->ApsdWait) {
            c->ApsdWait--;
            return;
        }
        if (c->ApsdTries < 3u) {
            c->ApsdTries++;
            c->ApsdWait = 4;
            SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_CMD_APSD, 0x01, 0x01);
            BattLog("smb5: apsd not done (0x%02x), run %u started\n", apsd_st, c->ApsdTries);
            return;
        }
        /* No result: use the current the charger or cable announces on the CC pin (Rp) */
        UCHAR snk = 0, raw = 10; /* 500 mA */
        SpmiReadByte(c, c->ApidTypec, REG_TYPEC_SNK_STATUS, &snk);
        if (snk & 0x02u)
            raw = 60; /* Rp 3.0 A */
        else if (snk & 0x04u)
            raw = 30; /* Rp 1.5 A */
        if (!c->PdActive)
            SpmiWriteByte(c->WrUsbin, REG_USBIN_ICL_CFG, raw);
        c->ApsdConfigured = TRUE;
        BattLog("smb5: no apsd result, CC says 0x%02x -> ICL=%umA (pd=%u)\n", snk, (ULONG)raw * 50u,
                c->PdActive ? 1u : 0u);
        return;
    }
    if (!NT_SUCCESS(SpmiReadByte(c, c->ApidUsbin, REG_USBIN_APSD_RESULT, &apsd_res)))
        return;

    UCHAR r = apsd_res & 0x7Fu;
    UCHAR icl_raw = 10;                              /* 500 mA default (SDP) */
    if (r & (0x40u | 0x20u | 0x10u | 0x08u | 0x02u)) /* QC3/QC2/FLOAT/DCP/OCP */
        icl_raw = 60;                                /* 3000 mA (AICL will safely throttle to adapter limit) */
    else if (r & 0x04u)                              /* CDP */
        icl_raw = 30;                                /* 1500 mA */

    SpmiWriteByte(c->WrUsbin, REG_USBIN_ADAPTER_ALLOW, 0x07); /* as Android */
    if (!c->PdActive)
        SpmiWriteByte(c->WrUsbin, REG_USBIN_ICL_CFG, icl_raw);
    c->ApsdConfigured = TRUE;
    BattLog("smb5: apsd=0x%02x res=0x%02x -> set ICL=%umA (pd=%u)\n", apsd_st, apsd_res, (ULONG)icl_raw * 50u,
            c->PdActive ? 1u : 0u);
}

/* ---- Charger input, measured by the PM8150B's ADC (peripheral 0x3100, Linux qcom-spmi-adc5.c) ---- */
#define PPID_PM8150B_VADC 0x231u
#define ADC_ABSOLUTE      0x28u /* calibration, decimation 840 */
#define ADC_RATIOMETRIC   0x18u
#define ADC_CH_CONN_THERM 0x4Fu /* USB connector thermistor, 100k pull-up */
#define ADC_CH_USB_IN_I   0x07u /* 0.2 V per A */
#define ADC_CH_MID_CHG    0x1Eu /* input voltage behind the input switch, divided by 6 (Android uses it for the PM8150B) \
                                 */

static void PdSleepMs(ULONG ms);

static BOOLEAN AdcReadUv(PBATT_CTX c, UCHAR ch, UCHAR dig, ULONG *uv)
{
    const USHORT a = PPID_PM8150B_VADC;
    UCHAR st = 0, d[2] = {0, 0};
    if (!NT_SUCCESS(SpmiWriteByte(a, 0x42, dig)))
        return FALSE;
    SpmiWriteByte(a, 0x43, 0x84); /* average of 16 */
    SpmiWriteByte(a, 0x44, ch);
    SpmiWriteByte(a, 0x45, 0x02); /* settle 200 us */
    SpmiWriteByte(a, 0x46, 0x80); /* on */
    SpmiWriteByte(a, 0x47, 0x80); /* convert */
    for (ULONG t = 0; t < 40u; t++) {
        PdSleepMs(2);
        if (!NT_SUCCESS(SpmiReadByte(c, a, 0x08, &st)))
            return FALSE;
        if ((st & 3u) == 1u) {
            if (!NT_SUCCESS(SpmiReadBurst(c, a, 0x50, d, 2)))
                return FALSE;
            ULONG code = (ULONG)d[0] | ((ULONG)d[1] << 8);
            if (code == 0x8000u)
                return FALSE;
            if (code > 0x70E4u + 0x800u)
                code = 0; /* small negative */
            *uv = (ULONG)(((ULONGLONG)code * 1875000ULL) / 0x70E4u);
            return TRUE;
        }
    }
    return FALSE;
}

/* Input voltage (mV) and current (mA, mean of four) */
static BOOLEAN MeasureInput(PBATT_CTX c, ULONG *mv, ULONG *ma)
{
    ULONG v = 0, i = 0, sum = 0;
    if (!AdcReadUv(c, ADC_CH_MID_CHG, ADC_ABSOLUTE, &v))
        return FALSE;
    for (ULONG n = 0; n < 4u; n++) {
        if (!AdcReadUv(c, ADC_CH_USB_IN_I, ADC_ABSOLUTE, &i))
            return FALSE;
        sum += i;
    }
    *mv = v * 6u / 1000u;
    *ma = sum / 800u;
    return TRUE;
}

static void LogInputLocked(PBATT_CTX c, const char *what, LONG batt_ma, UCHAR st1)
{
    ULONG mv = 0, ma = 0;
    UCHAR icl = 0, aicl = 0, path = 0;
    BOOLEAN ok = MeasureInput(c, &mv, &ma);
    SpmiReadByte(c, c->ApidDcdc, 0x08, &icl); /* input limit in effect, 50 mA units */
    SpmiReadByte(c, c->ApidDcdc, 0x0A, &aicl);
    SpmiReadByte(c, c->ApidDcdc, REG_DCDC_POWER_PATH, &path);
    UCHAR regs[9] = {0};
    for (ULONG i = 0; i < RTL_NUMBER_OF(regs); i++)
        SpmiReadByte(c, c->ApidChg, (UCHAR)(REG_CHG_STATUS_1 + i), &regs[i]);
    BattLog("chgr: status 1-9 %02x %02x %02x %02x %02x %02x %02x %02x %02x\n", regs[0], regs[1], regs[2], regs[3], regs[4],
            regs[5], regs[6], regs[7], regs[8]);
    UCHAR pause = 0xEE, jeita = 0xEE, fcc = 0xEE, fv = 0xEE;
    SpmiReadByte(c, c->ApidChg, REG_CHG_PAUSE_CMD, &pause);
    SpmiReadByte(c, c->ApidChg, REG_CHG_STATUS_7, &jeita);
    SpmiReadByte(c, c->ApidChg, REG_CHG_FCC_CFG, &fcc);
    SpmiReadByte(c, c->ApidChg, REG_CHG_FV_CFG, &fv);
    {
        static const USHORT r[] = {0x100B, 0x1042, 0x1051, 0x1107, 0x1150, 0x1306, 0x1310, 0x1342, 0x1344, 0x1360, 0x1365,
                                   0x1366, 0x1370};
        UCHAR x[RTL_NUMBER_OF(r)] = {0};
        for (ULONG i = 0; i < RTL_NUMBER_OF(r); i++) {
            USHORT apid = (r[i] >> 8) == 0x10 ? c->ApidChg : (r[i] >> 8) == 0x11 ? c->ApidDcdc : c->ApidUsbin;
            SpmiReadByte(c, apid, (UCHAR)r[i], &x[i]);
        }
        BattLog("dbg: 100b=%02x 1042=%02x 1051=%02x 1107=%02x 1150=%02x 1306=%02x 1310=%02x 1342=%02x 1344=%02x "
                "1360=%02x 1365=%02x 1366=%02x 1370=%02x\n",
                x[0], x[1], x[2], x[3], x[4], x[5], x[6], x[7], x[8], x[9], x[10], x[11], x[12]);
    }
    BattLog("chgr: pause=%02x temp=%02x fast-current=%umA float=%umV\n", pause, jeita, (ULONG)fcc * 50u,
            3600u + (ULONG)fv * 10u);
    BattLog("in: %s %umV %umA = %umW%s (limit %umA aicl=%02x path=%02x) battery %dmA chg=%02x\n", what, mv, ma,
            mv * ma / 1000u, ok ? "" : " NOT MEASURED", (ULONG)icl * 50u, aicl, path, -batt_ma, st1);
}

/* ---- Wireless charging ----
 * The Mi 10's wireless receiver starts by itself on a pad and feeds the USB input of the charger (Android:
 * mi,wireless-by-usbin) with 5 to 6.5 V. It must be loaded slowly: 50 mA more per poll, up to 800 mA (Android:
 * BPP_DEFAULT_CURRENT). Every step is checked; when the voltage sags or the charger stalls, the input is restarted 100
 * mA lower and stays there. No charger detection and no USB-PD here, there is no cable. More than about 4 W needs the
 * receiver's own I2C protocol and is not done. */
#define WLS_MAX_STEP 16u   /* 800 mA in 50 mA steps */
#define WLS_MIN_MV   5200u /* Android backs off below this */

static void WirelessLocked(PBATT_CTX c, BOOLEAN present)
{
    if (!c->WrUsbin)
        return;
    if (!present) {
        if (c->WlsStep) {
            SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_CMD_ICL_OVR, 0x01, 0x00);
            if (!c->Guard.port_hot)
                SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_CMD_IL, 0x01, 0x00);
            SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_LOAD_CFG, 0x10, 0x00);
            SpmiWriteByte(c->WrUsbin, REG_USBIN_ADAPTER_ALLOW, 0x07); /* as Android */
            c->WlsStep = 0;
            c->WlsDone = FALSE;
            c->ApsdConfigured = FALSE;
            BattLog("wls: wireless power gone\n");
        }
        return;
    }
    if (!c->WlsStep) {
        SpmiWriteByte(c->WrUsbin, REG_USBIN_ADAPTER_ALLOW, 0x0C); /* any voltage from 5 to 12 V */
        SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_ICL_OPT, 0x01, 0x01);
        SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_CMD_ICL_OVR, 0x01,
                       0x01); /* Android: SW_OVERRIDE_NO_CC_MODE */
        SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_LOAD_CFG, 0x10, 0x10);
        c->WlsStep = 2;
        c->WlsBad = 0;
    } else {
        ULONG mv = 0, ma = 0;
        UCHAR aicl = 0;
        if (!MeasureInput(c, &mv, &ma))
            return;
        SpmiReadByte(c, c->ApidDcdc, 0x0A, &aicl);
        BOOLEAN stalled = (ma < 20u && !(aicl & 0x01u)); /* no current and AICL not finished */
        if (stalled || mv < WLS_MIN_MV) {
            /* While climbing one bad reading is enough, later it takes three in a row */
            if (c->WlsDone && ++c->WlsBad < 3u)
                return;
            c->WlsBad = 0;
            c->WlsStep = (UCHAR)(c->WlsStep > 4u ? c->WlsStep - 2u : 2u);
            c->WlsDone = TRUE;
            BattLog("wls: %s at %umV %umA, input restarted with %umA\n", stalled ? "stalled" : "voltage too low", mv,
                    ma, (ULONG)c->WlsStep * 50u);
            SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_CMD_IL, 0x01, 0x01);
            PdSleepMs(100);
        } else {
            c->WlsBad = 0;
            if (c->WlsDone)
                return;
            if (c->WlsStep >= WLS_MAX_STEP) {
                c->WlsDone = TRUE;
                BattLog("wls: full input current reached (%umV %umA)\n", mv, ma);
                return;
            }
            c->WlsStep++;
        }
    }
    SpmiWriteByte(c->WrUsbin, REG_USBIN_ICL_CFG, c->WlsStep); /* 50 mA units */
    if (!c->Guard.port_hot)
        SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_CMD_IL, 0x01, 0x00);
    if (c->WrMisc)
        SpmiUpdateBits(c, c->ApidMisc, c->WrMisc, 0x44, 0x01, 0x01); /* RERUN_AICL: use the new limit */
    if (!c->WlsDone)
        BattLog("wls: wireless power, ICL=%umA\n", (ULONG)c->WlsStep * 50u);
}

/* ---- PM8150B USB-PD 2.0/3.0 Sink Negotiation (up to 9V @ 3A = 27W) ---- */
static void PdSleepMs(ULONG ms)
{
    LARGE_INTEGER li;
    li.QuadPart = -(LONGLONG)ms * 10000LL;
    KeDelayExecutionThread(KernelMode, FALSE, &li);
}

static void PdClearTxControl(PBATT_CTX c)
{
    UCHAR dummy = 0;
    SpmiWriteByte(c->WrPdphy, REG_PDPHY_TX_CONTROL, 0x00);
    SpmiReadByte(c, c->ApidPdphy, REG_PDPHY_TX_CONTROL, &dummy);
}

static BOOLEAN PdReceiveMsg(PBATT_CTX c, USHORT *out_hdr, ULONG *out_objs, ULONG *out_nobj)
{
    UCHAR latched = 0, rx_ack = 0;
    SpmiReadByte(c, c->ApidPdphy, REG_PDPHY_INT_LATCHED_STS, &latched);
    SpmiReadByte(c, c->ApidPdphy, REG_PDPHY_RX_ACK, &rx_ack);
    if (!(latched & PDPHY_IRQ_MSG_RX) && !(rx_ack & 0x01u))
        return FALSE;

    UCHAR rx_size = 0, rx_status = 0;
    SpmiReadByte(c, c->ApidPdphy, REG_PDPHY_RX_SIZE, &rx_size);
    SpmiReadByte(c, c->ApidPdphy, REG_PDPHY_RX_STATUS, &rx_status);

    ULONG size = (ULONG)rx_size + 1u;
    UCHAR buf[32];
    RtlZeroMemory(buf, sizeof(buf));
    BOOLEAN ok = FALSE;
    if (size >= 2u && size <= 30u) {
        if (NT_SUCCESS(SpmiReadBytes(c, c->ApidPdphy, REG_PDPHY_RX_BUFFER, buf, size)))
            ok = TRUE;
    }

    /* Return RX buffer ownership to hardware immediately */
    SpmiWriteByte(c->WrPdphy, REG_PDPHY_RX_ACK, 0x00);
    SpmiWriteByte(c->WrPdphy, REG_PDPHY_INT_LATCHED_CLR, PDPHY_IRQ_MSG_RX);

    if (!ok || (rx_status & 0x07u) != 0u) /* only SOP */
        return FALSE;

    USHORT hdr = (USHORT)((ULONG)buf[0] | ((ULONG)buf[1] << 8));
    ULONG nobj = ((ULONG)hdr >> 12) & 0x07u;
    if (2u + nobj * 4u > size)
        nobj = (size - 2u) / 4u;
    for (ULONG i = 0; i < nobj && i < 7u; i++) {
        ULONG o = 2u + i * 4u;
        out_objs[i] = (ULONG)buf[o] | ((ULONG)buf[o + 1] << 8) | ((ULONG)buf[o + 2] << 16) | ((ULONG)buf[o + 3] << 24);
    }
    *out_hdr = hdr;
    *out_nobj = nobj;
    return TRUE;
}

static BOOLEAN PdTransmitMsg(PBATT_CTX c, USHORT hdr, const ULONG *objs, ULONG nobj)
{
    UCHAR rx_ack = 0;
    SpmiReadByte(c, c->ApidPdphy, REG_PDPHY_RX_ACK, &rx_ack);
    if (rx_ack & 0x01u)
        return FALSE; /* RX pending */

    PdClearTxControl(c);
    SpmiWriteByte(c->WrPdphy, REG_PDPHY_TX_BUFFER_HDR, (UCHAR)(hdr & 0xFFu));
    SpmiWriteByte(c->WrPdphy, REG_PDPHY_TX_BUFFER_HDR + 1, (UCHAR)((hdr >> 8) & 0xFFu));
    for (ULONG i = 0; i < nobj && i < 7u; i++) {
        ULONG v = objs[i];
        UCHAR base = (UCHAR)(REG_PDPHY_TX_BUFFER_DATA + i * 4u);
        SpmiWriteByte(c->WrPdphy, base + 0, (UCHAR)(v & 0xFFu));
        SpmiWriteByte(c->WrPdphy, base + 1, (UCHAR)((v >> 8) & 0xFFu));
        SpmiWriteByte(c->WrPdphy, base + 2, (UCHAR)((v >> 16) & 0xFFu));
        SpmiWriteByte(c->WrPdphy, base + 3, (UCHAR)((v >> 24) & 0xFFu));
    }

    UCHAR tx_size = (UCHAR)(2u + nobj * 4u - 1u);
    SpmiWriteByte(c->WrPdphy, REG_PDPHY_TX_SIZE, tx_size);
    SpmiWriteByte(c->WrPdphy, REG_PDPHY_INT_LATCHED_CLR,
                  PDPHY_IRQ_MSG_TX | PDPHY_IRQ_MSG_TX_FAIL | PDPHY_IRQ_MSG_TX_DISCARD);
    PdClearTxControl(c);

    /* Retry=3 (bits[6:5]=3 -> 0x60), Frame=SOP (0), SEND_MSG (bit 0 = 1) */
    SpmiWriteByte(c->WrPdphy, REG_PDPHY_TX_CONTROL, 0x61);
    c->PdMsgId = (UCHAR)((c->PdMsgId + 1u) & 7u);

    for (ULONG t = 0; t < 25u; t++) {
        UCHAR st = 0;
        SpmiReadByte(c, c->ApidPdphy, REG_PDPHY_INT_LATCHED_STS, &st);
        if (st & PDPHY_IRQ_MSG_TX) {
            SpmiWriteByte(c->WrPdphy, REG_PDPHY_INT_LATCHED_CLR, PDPHY_IRQ_MSG_TX);
            return TRUE;
        }
        if (st & (PDPHY_IRQ_MSG_TX_FAIL | PDPHY_IRQ_MSG_TX_DISCARD)) {
            SpmiWriteByte(c->WrPdphy, REG_PDPHY_INT_LATCHED_CLR, PDPHY_IRQ_MSG_TX_FAIL | PDPHY_IRQ_MSG_TX_DISCARD);
            return FALSE;
        }
        PdSleepMs(1);
    }
    return FALSE;
}

static void UsbPdDisableLocked(PBATT_CTX c)
{
    if (c->WrPdphy) {
        SpmiWriteByte(c->WrPdphy, REG_PDPHY_TX_CONTROL, 0x00);
        SpmiWriteByte(c->WrPdphy, REG_PDPHY_FRAME_FILTER, 0x00);
        SpmiWriteByte(c->WrPdphy, REG_PDPHY_EN_CONTROL, 0x00);
    }
    if (c->WrUsbin && c->PdActive) {
        SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_LOAD_CFG, 0x10, 0x00);
        SpmiWriteByte(c->WrUsbin, REG_USBIN_ALLOW_OVR, 0x00);
    }
    c->PdAttempted = FALSE;
    c->PdActive = FALSE;
    c->PdVoltageMv = 0;
    c->PdCurrentMa = 0;
    c->PdMsgId = 0;
}

static void UsbPdNegotiateLocked(PBATT_CTX c)
{
    if (!c->WrPdphy || c->ApidPdphy == SPMI_NO_APID || c->PdAttempted)
        return;
    c->PdAttempted = TRUE;
    c->PdActive = FALSE;
    c->PdMsgId = 0;

    /* Permit 5V/9V input on SMB5 before requesting higher voltage */
    if (c->WrUsbin)
        SpmiWriteByte(c->WrUsbin, REG_USBIN_ADAPTER_ALLOW, 0x07); /* as Android */

    /* Reset & enable PDPHY (PD 2.0, Sink, UFP) */
    SpmiWriteByte(c->WrPdphy, REG_PDPHY_TX_CONTROL, 0x00);
    SpmiWriteByte(c->WrPdphy, REG_PDPHY_FRAME_FILTER, 0x00);
    SpmiWriteByte(c->WrPdphy, REG_PDPHY_EN_CONTROL, 0x00);
    PdSleepMs(1);

    SpmiWriteByte(c->WrPdphy, REG_PDPHY_MSG_CONFIG, 0x01);   /* Rev 2.0, PR=Sink, DR=UFP */
    SpmiWriteByte(c->WrPdphy, REG_PDPHY_EN_CONTROL, 0x01);   /* ENABLE */
    SpmiWriteByte(c->WrPdphy, REG_PDPHY_FRAME_FILTER, 0x21); /* EN_SOP | EN_HARD_RESET */
    SpmiWriteByte(c->WrPdphy, REG_PDPHY_INT_EN_SET, 0x7F);
    SpmiWriteByte(c->WrPdphy, REG_PDPHY_INT_LATCHED_CLR, 0xFF);
    SpmiWriteByte(c->WrPdphy, REG_PDPHY_RX_ACK, 0x00); /* Give RX buffer to HW */

    USHORT hdr = 0;
    ULONG objs[7];
    ULONG nobj = 0;
    BOOLEAN got_src_cap = FALSE;

    /* Phase 1: Wait up to 350ms for unsolicited Source_Capabilities, then send Get_Source_Cap */
    for (ULONG t = 0; t < 1100u; t++) {
        if (t == 600u) {
            /* A charger that already has a contract (driver restart, or set up before Windows started) sends nothing
             * until it is reset: a soft reset keeps the voltage and makes it announce its offers again. */
            c->PdMsgId = 0;
            BOOLEAN sent = PdTransmitMsg(c, (USHORT)((1u << 6) | 0x0Du), NULL, 0);
            BattLog("pd: sent Soft_Reset tx=%u\n", sent ? 1u : 0u);
        }
        if (t == 350u) {
            USHORT get_cap_hdr = (USHORT)(((ULONG)c->PdMsgId << 9) | (1u << 6) | 0x07u);
            BOOLEAN sent = PdTransmitMsg(c, get_cap_hdr, NULL, 0);
            BattLog("pd: sent Get_Source_Cap tx=%u\n", sent ? 1u : 0u);
        }
        if (PdReceiveMsg(c, &hdr, objs, &nobj)) {
            UCHAR mtype = (UCHAR)(hdr & 0x1Fu);
            if (nobj >= 1u && mtype == 0x01u) { /* Source_Capabilities */
                got_src_cap = TRUE;
                break;
            }
        }
        PdSleepMs(1);
    }

    if (!got_src_cap) {
        BattLog("pd: no Source_Capabilities (standard 5V/non-PD charger)\n");
        SpmiWriteByte(c->WrPdphy, REG_PDPHY_FRAME_FILTER, 0x00);
        SpmiWriteByte(c->WrPdphy, REG_PDPHY_EN_CONTROL, 0x00);
        return;
    }

    /* Phase 2: Select best Fixed PDO <= 9000mV (capped at 3000mA = 27W max) */
    ULONG best_idx = 0, best_mv = 5000, best_ma = 500, best_mw = 0;
    for (ULONG i = 0; i < nobj && i < 7u; i++) {
        ULONG pdo = objs[i];
        ULONG ptype = (pdo >> 30) & 3u;
        if (ptype == 0u) { /* Fixed Supply */
            ULONG mv = ((pdo >> 10) & 0x3FFu) * 50u;
            ULONG ma = (pdo & 0x3FFu) * 10u;
            BattLog("pd: PDO[%u] Fixed %umV %umA\n", i + 1u, mv, ma);
            if (mv >= 5000u && mv <= 9000u) {
                ULONG req_ma = (ma > 3000u) ? 3000u : ma;
                ULONG mw = (mv * req_ma) / 1000u;
                if (mw > best_mw) {
                    best_mw = mw;
                    best_idx = i;
                    best_mv = mv;
                    best_ma = req_ma;
                }
            }
        } else {
            BattLog("pd: PDO[%u] type=%u raw=0x%08x\n", i + 1u, ptype, pdo);
        }
    }

    /* Phase 3: Transmit Request RDO immediately (within <5ms of Source_Capabilities) */
    ULONG op_10ma = best_ma / 10u;
    ULONG rdo = ((best_idx + 1u) << 28) | (1u << 25) /* USB Comm */ | (1u << 24) /* No Suspend */ |
                ((op_10ma & 0x3FFu) << 10) | (op_10ma & 0x3FFu);
    USHORT req_hdr = (USHORT)((1u << 12) | ((ULONG)c->PdMsgId << 9) | (1u << 6) | 0x02u);
    BOOLEAN tx_ok = PdTransmitMsg(c, req_hdr, &rdo, 1);
    BattLog("pd: Request PDO[%u] %umV @ %umA (rdo=0x%08x) tx=%u\n", best_idx + 1u, best_mv, best_ma, rdo,
            tx_ok ? 1u : 0u);
    if (!tx_ok)
        return;

    /* Phase 4: Wait up to 600ms for Accept + PS_RDY */
    BOOLEAN got_accept = FALSE, got_psrdy = FALSE;
    for (ULONG t = 0; t < 600u; t++) {
        if (PdReceiveMsg(c, &hdr, objs, &nobj)) {
            UCHAR mtype = (UCHAR)(hdr & 0x1Fu);
            if (nobj == 0u) {
                if (mtype == 0x03u) { /* Accept */
                    got_accept = TRUE;
                    BattLog("pd: Accept received\n");
                } else if (mtype == 0x06u) { /* PS_RDY */
                    got_psrdy = TRUE;
                    BattLog("pd: PS_RDY received!\n");
                    break;
                } else if (mtype == 0x04u) { /* Reject */
                    BattLog("pd: Reject received\n");
                    break;
                }
            }
        }
        PdSleepMs(1);
    }

    if (got_psrdy || got_accept) {
        c->PdActive = TRUE;
        c->PdVoltageMv = best_mv;
        c->PdCurrentMa = best_ma;
        if (c->WrUsbin) {
            UCHAR icl_raw = (UCHAR)(best_ma / 50u);
            if (icl_raw > 60u)
                icl_raw = 60u;
            if (icl_raw < 10u)
                icl_raw = 10u;
            SpmiWriteByte(c->WrUsbin, REG_USBIN_ADAPTER_ALLOW, 0x07); /* as Android */
            /* As Android for a contract (SW_OVERRIDE_HC_MODE): without "override after APSD" the charger keeps the
             * limit of its own charger detection (500 mA), and the phone drains the battery on a 9 V charger. */
            SpmiWriteByte(c->WrUsbin, REG_USBIN_ICL_CFG, icl_raw);
            SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_ICL_OPT, 0x01, 0x01);
            SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_CMD_ICL_OVR, 0x01, 0x00);
            SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_LOAD_CFG, 0x10, 0x10);
            /* without this the charger calls 9 V an over-voltage, takes no current and pauses charging */
            SpmiWriteByte(c->WrUsbin, REG_USBIN_ALLOW_OVR, best_mv > 5000u ? 0x02 : 0x01);
            c->ApsdConfigured = TRUE; /* the contract decides the current */
            BattLog("pd: CONTRACT ACTIVE %umV @ %umA -> SMB5 ICL=%umA\n", best_mv, best_ma, (ULONG)icl_raw * 50u);
        }
        /* Brief 100ms tail to politely Reject any immediate DR_Swap/Get_Sink_Cap */
        for (ULONG t = 0; t < 100u; t++) {
            if (PdReceiveMsg(c, &hdr, objs, &nobj)) {
                UCHAR mtype = (UCHAR)(hdr & 0x1Fu);
                if (nobj == 0u && (mtype == 0x08u || mtype == 0x09u || mtype == 0x0Au)) {
                    USHORT rej_hdr = (USHORT)(((ULONG)c->PdMsgId << 9) | (1u << 6) | 0x04u);
                    PdTransmitMsg(c, rej_hdr, NULL, 0);
                }
            }
            PdSleepMs(1);
        }
    } else if (c->PdTries < 2u) {
        c->PdTries++; /* the charger speaks USB-PD but did not answer: again at the next poll */
        c->PdAttempted = FALSE;
        BattLog("pd: no answer to the request, try again (%u)\n", c->PdTries);
    }
}

static NTSTATUS SpmiInit(PBATT_CTX c)
{
    NTSTATUS st = SpmiOpen(c);
    if (!NT_SUCCESS(st))
        return st;

    c->ApidFgSoc = PPID_PM8150B_FG_SOC;
    c->ApidFgBat = PPID_PM8150B_FG_BAT;
    c->ApidFgAdc = PPID_PM8150B_FG_ADC;
    c->ApidChg = c->WrChg = PPID_PM8150B_CHG;
    c->ApidDcdc = c->WrDcdc = PPID_PM8150B_DCDC;
    c->ApidUsbin = c->WrUsbin = PPID_PM8150B_USBIN;
    c->ApidTypec = c->WrTypec = PPID_PM8150B_TYPEC;
    c->ApidMisc = c->WrMisc = PPID_PM8150B_MISC;
    c->ApidPdphy = c->WrPdphy = PPID_PM8150B_PDPHY;
    c->ApidGpio12 = c->WrGpio12 = PPID_PM8150B_GPIO12;

    /* The charger must identify itself (peripheral type 0x02) before anything is written. */
    UCHAR type[2] = {0, 0};
    st = SpmiReadBurst(c, c->ApidChg, 0x04, type, 2);
    BattLog("spmi: qcspmi open, charger type=%02x/%02x st=0x%x\n", type[0], type[1], (ULONG)st);
    if (!NT_SUCCESS(st) || type[0] == 0x00 || type[0] == 0xFF) {
        SpmiClose();
        return NT_SUCCESS(st) ? STATUS_DEVICE_DOES_NOT_EXIST : st;
    }

    /* Enable PM8150B GPIO 5 (0x2C4, vdd_boost_vreg): shared 5V boost feeding FTS521 touch AVDD & OTG */
    {
        const USHORT g5 = 0x2C4u;
        UCHAR v44 = 0;
        SpmiWriteByte(g5, 0x41, 0x00); /* VIN0 */
        SpmiWriteByte(g5, 0x45, 0x01); /* CMOS push-pull */
        SpmiWriteByte(g5, 0x44, 0x80); /* OUTPUT HIGH */
        SpmiWriteByte(g5, 0x40, 0x01); /* MODE = OUTPUT */
        SpmiWriteByte(g5, 0x46, 0x80); /* MASTER_EN */
        SpmiReadByte(c, g5, 0x44, &v44);
        BattLog("spmi: vdd_boost_vreg PM8150B_GPIO5 (0x44=%02x)\n", v44);
    }
    Smb5InitHw(c);
    return STATUS_SUCCESS;
}

static BOOLEAN SetChargerReg(PBATT_CTX c, UCHAR reg, UCHAR want)
{
    UCHAR v = 0;
    if (!NT_SUCCESS(SpmiReadByte(c, c->ApidChg, reg, &v)))
        return FALSE;
    if (v == want)
        return TRUE;
    SpmiWriteByte(c->WrChg, reg, want);
    return NT_SUCCESS(SpmiReadByte(c, c->ApidChg, reg, &v)) && v == want;
}

/* The only place that switches charging on. Runs with every sample. */
static void ChargeGuardLocked(PBATT_CTX c, const UMI_BATT_SAMPLE *s, BOOLEAN readings_ok)
{
    if (!c->WrChg || c->ApidChg == SPMI_NO_APID)
        return;
    UCHAR st2 = 0, st7 = 0;
    ULONG uv = 0;
    BOOLEAN ok = readings_ok;
    ok = NT_SUCCESS(SpmiReadByte(c, c->ApidChg, REG_CHG_STATUS_2, &st2)) && ok;
    ok = NT_SUCCESS(SpmiReadByte(c, c->ApidChg, REG_CHG_STATUS_7, &st7)) && ok;
    ok = AdcReadUv(c, ADC_CH_CONN_THERM, ADC_RATIOMETRIC, &uv) && ok;
    int port = guard_port_temp(uv);
    unsigned hold = charge_guard(&c->Guard, ok, (int)s->TempTenthK - 2732, (int)s->VoltageMv, port,
                                 (st2 & 0x02) || (st7 & 0x0F));
    /* limits first, then the switch */
    if (!SetChargerReg(c, REG_CHG_FV_CFG, (UCHAR)((c->Guard.fv_mv - 3600) / 10)) ||
        !SetChargerReg(c, REG_CHG_FCC_CFG, (UCHAR)(c->Guard.fcc_ma / 50)))
        hold |= HOLD_UNKNOWN;
    if (c->WrUsbin) {
        if (hold & HOLD_PORT)
            SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_CMD_IL, 0x01, 0x01);
        else if (c->ChargeHold & HOLD_PORT)
            SpmiUpdateBits(c, c->ApidUsbin, c->WrUsbin, REG_USBIN_CMD_IL, 0x01, 0x00);
    }
    SpmiUpdateBits(c, c->ApidChg, c->WrChg, REG_CHG_ENABLE_CMD, 0x01, hold ? 0x00 : 0x01);
    if (c->WrMisc)
        SpmiWriteByte(c->WrMisc, REG_MISC_WD_PET, 0x01);
    if (hold != c->ChargeHold)
        BattLog("guard: charging %s (hold=%02x batt %d dC %umV port %d dC, limit %dmA %dmV, chg %02x %02x)\n",
                hold ? "off" : "allowed", hold, (int)s->TempTenthK - 2732, s->VoltageMv, port, c->Guard.fcc_ma,
                c->Guard.fv_mv, st2, st7);
    c->ChargeHold = hold;
}

static BOOLEAN ReadHardwareSampleLocked(PBATT_CTX c, UMI_BATT_SAMPLE *out)
{
    UMI_BATT_SAMPLE s;
    RtlZeroMemory(&s, sizeof(s));
    s.TempTenthK = c->Sample.Valid ? c->Sample.TempTenthK : 2982u;
    BOOLEAN temp_ok = FALSE, volt_ok = FALSE; /* read now, not carried over */

    /* 1. Atomic 2-byte SOC read (0x4009..0x400A): both bytes must match */
    UCHAR cap[2] = {0, 0};
    if (!NT_SUCCESS(SpmiReadBurst(c, c->ApidFgSoc, REG_FG_MONOTONIC_SOC, cap, 2))) {
        ChargeGuardLocked(c, &s, FALSE);
        return FALSE;
    }
    s.CapRaw0 = cap[0];
    s.CapRaw1 = cap[1];
    if (cap[0] != cap[1] && c->Sample.Valid) {
        s.SocPercent = c->Sample.SocPercent;
    } else {
        UCHAR cv = (cap[0] == cap[1]) ? cap[0] : (cap[0] ? cap[0] : cap[1]);
        ULONG raw_soc;
        if (cv == 0)
            raw_soc = 0;
        else if (cv >= 255)
            raw_soc = 100;
        else {
            raw_soc = (((ULONG)(cv - 1) * 98u) + 126u) / 253u + 1u;
            if (raw_soc > 100u)
                raw_soc = 100u;
        }
        s.SocPercent = raw_soc;
    }
    s.CapacityMwh = (s.SocPercent * UMI_DESIGN_MWH) / 100u;

    /* 2. Atomic 2-byte Voltage read (0x41A0..0x41A1) */
    UCHAR vb[2] = {0, 0};
    ULONG mv_calc = (c->Sample.Valid && c->Sample.VoltageMv != BATTERY_UNKNOWN_VOLTAGE) ? c->Sample.VoltageMv : 3850u;
    if (NT_SUCCESS(SpmiReadBurst(c, c->ApidFgBat, REG_FG_BATT_VOLTAGE, vb, 2))) {
        USHORT raw_v = (USHORT)((ULONG)vb[0] | ((ULONG)vb[1] << 8));
        ULONG mv = (ULONG)(((ULONGLONG)raw_v * 122070ULL) / 1000000ULL);
        if (mv >= 2500u && mv <= 5000u) {
            s.VoltageMv = mv;
            mv_calc = mv;
            volt_ok = TRUE;
        } else {
            s.VoltageMv = c->Sample.Valid ? c->Sample.VoltageMv : BATTERY_UNKNOWN_VOLTAGE;
        }
    } else {
        s.VoltageMv = c->Sample.Valid ? c->Sample.VoltageMv : BATTERY_UNKNOWN_VOLTAGE;
    }

    /* 3. Atomic 2-byte Current read (0x41A2..0x41A3) */
    UCHAR cb[2] = {0, 0};
    BOOLEAN cur_ok = FALSE;
    if (NT_SUCCESS(SpmiReadBurst(c, c->ApidFgBat, REG_FG_BATT_CURRENT, cb, 2))) {
        SHORT raw_i = (SHORT)((USHORT)cb[0] | ((USHORT)cb[1] << 8));
        LONGLONG ua = ((LONGLONG)raw_i * 488281LL) / 1000LL;
        s.CurrentMa = (LONG)(ua / 1000LL);
        s.RateMw = -(LONG)(((LONGLONG)s.CurrentMa * (LONGLONG)mv_calc) / 1000LL);
        cur_ok = TRUE;
    } else {
        s.RateMw = (LONG)BATTERY_UNKNOWN_RATE;
    }

    /* 4. Atomic 2-byte Temperature read (0x4288..0x4289) */
    if (c->ApidFgAdc != SPMI_NO_APID) {
        UCHAR tb[2] = {0, 0};
        if (NT_SUCCESS(SpmiReadBurst(c, c->ApidFgAdc, REG_FG_ADC_BATT_TEMP, tb, 2))) {
            SHORT raw_t = (SHORT)((USHORT)tb[0] | ((USHORT)tb[1] << 8));
            s.RawTemp = (USHORT)raw_t;
            /* Whole degrees C (the log moves in steps of 1). Anything else is no reading: the charge guard then holds. */
            if (raw_t >= -40 && raw_t <= 100 && raw_t != 0) {
                s.TempTenthK = (ULONG)((LONG)raw_t * 10 + 2732);
                temp_ok = TRUE;
            }
        }
    }

    /* 5. Automatic 5V OTG VBUS Boost + VCONN + Charger Online & Charging State */
    BOOLEAN got_usb = FALSE;
    BOOLEAN otg_src = FALSE;
    UCHAR usbin = 0, tc_src = 0, tc_misc = 0;
    if (c->ApidTypec != SPMI_NO_APID) {
        SpmiReadByte(c, c->ApidTypec, REG_TYPEC_SRC_STATUS, &tc_src);
        SpmiReadByte(c, c->ApidTypec, REG_TYPEC_MISC_STATUS, &tc_misc);
        /* Source attached: CC_ATTACHED (bit0) + SNK_SRC_MODE=SRC (bit6).
         * Exclude audio Ra/Ra (0x01) only on initial attach; once OTG+VCONN is active,
         * active USB-C hubs can transiently report tc_src=0x01 while staying attached in SRC mode,
         * so keep OTG VBUS latched ON until CC_ATTACHED or SRC mode drops. */
        if (c->PrevOtgOn) {
            if ((tc_misc & 0x41u) == 0x41u || (tc_src & 0x0Cu))
                otg_src = TRUE;
        } else {
            if (((tc_misc & 0x41u) == 0x41u && (tc_src & 0x1Fu) != 0x01u) || (tc_src & 0x0Cu))
                otg_src = TRUE;
        }
    }
    if (c->Guard.port_hot)
        otg_src = FALSE;
    if (c->WrDcdc && otg_src != c->PrevOtgOn) {
        /* 1. Drive Xiaomi Mi 10 external 5V OTG boost IC via PM8150B GPIO12 (0xCB00, active-high) */
        if (c->WrGpio12) {
            if (otg_src) {
                SpmiWriteByte(c->WrGpio12, 0x41, 0x00); /* DIG_VIN_CTL = VIN0 */
                SpmiWriteByte(c->WrGpio12, 0x42, 0x05); /* DIG_PULL_CTL = NO_PULL */
                SpmiWriteByte(c->WrGpio12, 0x45, 0x01); /* DIG_OUT_CTL = CMOS push-pull */
                SpmiWriteByte(c->WrGpio12, 0x44, 0x80); /* LV_MV_DIG_OUT_SOURCE_CTL = HIGH (invert=1, src=0) */
                SpmiWriteByte(c->WrGpio12, 0x40, 0x01); /* MODE_CTL = OUTPUT */
                SpmiWriteByte(c->WrGpio12, 0x46, 0x80); /* EN_CTL = MASTER_EN */
            } else {
                SpmiWriteByte(c->WrGpio12, 0x44, 0x00); /* OUTPUT LOW */
            }
        }
        /* 2. Also toggle PM8150B internal SMB5 OTG boost + VCONN */
        SpmiUpdateBits(c, c->ApidDcdc, c->WrDcdc, REG_DCDC_CMD_OTG, 0x01, otg_src ? 0x01 : 0x00);
        if (c->WrTypec) {
            if (otg_src && (tc_src & 0x04u)) {
                /* Enable VCONN on opposite CC pin for active Ra+Rd USB-C hubs/adapters */
                UCHAR vconn_ori = (tc_misc & 0x02u) ? 0x00u : 0x04u;
                SpmiUpdateBits(c, c->ApidTypec, c->WrTypec, REG_TYPEC_VCONN_CTRL, 0x07, (UCHAR)(vconn_ori | 0x03u));
            } else if (!otg_src) {
                SpmiUpdateBits(c, c->ApidTypec, c->WrTypec, REG_TYPEC_VCONN_CTRL, 0x02, 0x00);
            }
        }
        c->PrevOtgOn = otg_src;
        BattLog("smb5: OTG 5V VBUS %s (tc_misc=0x%02x tc_src=0x%02x g12=%u)\n", otg_src ? "ON" : "OFF", tc_misc, tc_src,
                c->WrGpio12 ? 1u : 0u);
    }
    if (c->ApidUsbin != SPMI_NO_APID && NT_SUCCESS(SpmiReadByte(c, c->ApidUsbin, REG_USBIN_INT_RT_STS, &usbin))) {
        got_usb = TRUE;
        s.UsbOnline = (!otg_src && ((usbin & (1u << 4)) != 0));
    }

    /* Wireless power: DCIN_PON is set and no cable is attached (CC_ATTACHED clear) */
    UCHAR dcin = 0;
    SpmiReadByte(c, PPID_PM8150B_DCIN, REG_DCIN_INT_RT_STS, &dcin);
    BOOLEAN wls = (got_usb && s.UsbOnline && (dcin & 0x40u) && !(tc_misc & 0x01u));
    if ((usbin & 0x10u) != c->LastPort[0] || (dcin & 0x40u) != c->LastPort[1] || (tc_misc & 0x01u) != c->LastPort[2]) {
        c->LastPort[0] = usbin & 0x10u;
        c->LastPort[1] = dcin & 0x40u;
        c->LastPort[2] = tc_misc & 0x01u;
        c->PlugTicks = 0;
        BattLog("port: usbin=%02x dcin=%02x cc=%02x\n", usbin, dcin, tc_misc);
    }
    if (got_usb)
        WirelessLocked(c, wls);

    if (got_usb) {
        if (s.UsbOnline) {
            if (!wls) {
                if (!c->PrevUsbOnline || !c->ApsdConfigured)
                    Smb5ConfigurePluggedInLocked(c);
                /* Not with the first sample: the negotiation takes up to 11 s and Windows waits for this device then.
                 */
                if (c->Sample.Valid && (!c->PrevUsbOnline || !c->PdAttempted))
                    UsbPdNegotiateLocked(c);
            }
            s.PowerState = BATTERY_POWER_ON_LINE;
            UCHAR st1 = 0, st2 = 0;
            if (c->ApidChg != SPMI_NO_APID && NT_SUCCESS(SpmiReadByte(c, c->ApidChg, REG_CHG_STATUS_1, &st1)) &&
                NT_SUCCESS(SpmiReadByte(c, c->ApidChg, REG_CHG_STATUS_2, &st2))) {
                s.ChgStat1 = st1;
                s.ChgStat2 = st2;
                UCHAR chg_mode = st1 & 0x07u;
                if (!(st2 & (1u << 5)) && chg_mode <= 4u && s.SocPercent < 100u)
                    s.PowerState |= BATTERY_CHARGING;
            } else if (cur_ok && s.CurrentMa < -5 && s.SocPercent < 100u) {
                s.PowerState |= BATTERY_CHARGING;
            }
        } else {
            c->ApsdConfigured = FALSE;
            c->ApsdTries = 0;
            c->ApsdWait = 0;
            c->PdTries = 0;
            if (c->PdAttempted || c->PdActive)
                UsbPdDisableLocked(c);
            s.PowerState = BATTERY_DISCHARGING;
        }
        c->PrevUsbOnline = s.UsbOnline;
    } else {
        if (cur_ok && s.CurrentMa < -20) {
            s.UsbOnline = TRUE;
            s.PowerState = BATTERY_POWER_ON_LINE | (s.SocPercent < 100u ? BATTERY_CHARGING : 0);
        } else {
            s.PowerState = BATTERY_DISCHARGING;
        }
    }

    ChargeGuardLocked(c, &s, temp_ok && volt_ok);

    if ((s.PowerState & BATTERY_DISCHARGING) && s.SocPercent <= 5u)
        s.PowerState |= BATTERY_CRITICAL;

    /* What really comes in: every second in the first half minute after a change, then every 15 s */
    if (s.UsbOnline && (c->PlugTicks < 30u || (c->PlugTicks % 15u) == 0))
        LogInputLocked(c, wls ? "wireless" : "cable", s.CurrentMa, s.ChgStat1);
    c->PlugTicks++;

    /* A weak or failing charger drops out for about 3 s again and again, and Windows lights the screen at every change.
     * Windows is told "unplugged" only after UMI_UNPLUG_HOLD without power; charging itself is not affected. */
    ULONGLONG now = KeQueryInterruptTime();
    if (s.PowerState & BATTERY_POWER_ON_LINE) {
        c->OnlineAt = now;
        c->OnlineState = s.PowerState;
    } else if (c->OnlineAt && now - c->OnlineAt < UMI_UNPLUG_HOLD) {
        s.PowerState = c->OnlineState;
    }

    if (cur_ok) {
        if ((s.PowerState & BATTERY_DISCHARGING) && s.RateMw > 0)
            s.RateMw = 0;
        if ((s.PowerState & BATTERY_CHARGING) && s.RateMw < 0)
            s.RateMw = 0;
    }

    s.Timestamp100ns = KeQueryInterruptTime();
    s.Valid = TRUE;
    *out = s;
    return TRUE;
}

/* ---- Battery Class Miniclass Callbacks ---- */
static NTSTATUS BattQueryTag(_In_ PVOID Context, _Out_ PULONG BatteryTag)
{
    UNREFERENCED_PARAMETER(Context);
    *BatteryTag = 1;
    return STATUS_SUCCESS;
}

static NTSTATUS BattQueryInformation(_In_ PVOID Context, _In_ ULONG BatteryTag,
                                     _In_ BATTERY_QUERY_INFORMATION_LEVEL Level, _In_ LONG AtRate,
                                     _Out_writes_bytes_to_(BufferLength, *ReturnedLength) PVOID Buffer,
                                     _In_ ULONG BufferLength, _Out_ PULONG ReturnedLength)
{
    PBATT_CTX c = (PBATT_CTX)Context;
    if (BatteryTag != 1)
        return STATUS_NO_SUCH_DEVICE;

    PVOID src = NULL;
    ULONG len = 0;
    BATTERY_INFORMATION bi;
    BATTERY_REPORTING_SCALE scale;
    BATTERY_MANUFACTURE_DATE mdate;
    ULONG ulval = 0;

    static const WCHAR kDevName[] = L"Xiaomi Mi 10 Battery";
    static const WCHAR kMfgName[] = L"Xiaomi";
    static const WCHAR kUniqueId[] = L"UMI-BM4N-001";
    static const WCHAR kSerial[] = L"UMI0001";

    switch (Level) {
    case BatteryInformation:
        RtlZeroMemory(&bi, sizeof(bi));
        bi.Capabilities = BATTERY_SYSTEM_BATTERY;
        bi.Technology = 1;
        bi.Chemistry[0] = 'L';
        bi.Chemistry[1] = 'I';
        bi.Chemistry[2] = 'O';
        bi.Chemistry[3] = 'N';
        bi.DesignedCapacity = UMI_DESIGN_MWH;
        bi.FullChargedCapacity = UMI_DESIGN_MWH;
        bi.DefaultAlert1 = UMI_ALERT_CRIT_MWH;
        bi.DefaultAlert2 = UMI_ALERT_LOW_MWH;
        src = &bi;
        len = sizeof(bi);
        break;
    case BatteryGranularityInformation:
        scale.Granularity = UMI_DESIGN_MWH / 100u;
        scale.Capacity = UMI_DESIGN_MWH;
        src = &scale;
        len = sizeof(scale);
        break;
    case BatteryTemperature:
        KeWaitForSingleObject(&c->Lock, Executive, KernelMode, FALSE, NULL);
        ulval = c->Sample.Valid ? c->Sample.TempTenthK : 2982u;
        KeReleaseMutex(&c->Lock, FALSE);
        src = &ulval;
        len = sizeof(ulval);
        break;
    case BatteryEstimatedTime: {
        UMI_BATT_SAMPLE s;
        KeWaitForSingleObject(&c->Lock, Executive, KernelMode, FALSE, NULL);
        s = c->Sample;
        KeReleaseMutex(&c->Lock, FALSE);
        LONG rate = (AtRate != 0) ? AtRate : s.RateMw;
        if (s.Valid && rate < -50 && rate != (LONG)BATTERY_UNKNOWN_RATE) {
            ULONGLONG secs = ((ULONGLONG)s.CapacityMwh * 3600ULL) / (ULONGLONG)(-rate);
            ulval = (secs > 0xFFFFFFFEULL) ? BATTERY_UNKNOWN_TIME : (ULONG)secs;
        } else {
            ulval = BATTERY_UNKNOWN_TIME;
        }
        src = &ulval;
        len = sizeof(ulval);
        break;
    }
    case BatteryDeviceName:
        src = (PVOID)kDevName;
        len = sizeof(kDevName);
        break;
    case BatteryManufactureName:
        src = (PVOID)kMfgName;
        len = sizeof(kMfgName);
        break;
    case BatteryUniqueID:
        src = (PVOID)kUniqueId;
        len = sizeof(kUniqueId);
        break;
    case BatterySerialNumber:
        src = (PVOID)kSerial;
        len = sizeof(kSerial);
        break;
    case BatteryManufactureDate:
        mdate.Day = 13;
        mdate.Month = 2;
        mdate.Year = 2020;
        src = &mdate;
        len = sizeof(mdate);
        break;
    default: return STATUS_INVALID_DEVICE_REQUEST;
    }

    *ReturnedLength = len;
    if (BufferLength < len)
        return STATUS_BUFFER_TOO_SMALL;
    RtlCopyMemory(Buffer, src, len);
    return STATUS_SUCCESS;
}

static NTSTATUS BattQueryStatus(_In_ PVOID Context, _In_ ULONG BatteryTag, _Out_ PBATTERY_STATUS BatteryStatus)
{
    PBATT_CTX c = (PBATT_CTX)Context;
    if (BatteryTag != 1)
        return STATUS_NO_SUCH_DEVICE;

    UMI_BATT_SAMPLE s;
    LARGE_INTEGER to;
    to.QuadPart = -500 * 10000LL;
    if (KeWaitForSingleObject(&c->Lock, Executive, KernelMode, FALSE, c->Sample.Valid ? &to : NULL) == STATUS_TIMEOUT) {
        s = c->Sample; /* busy with the charger: the last values */
        BatteryStatus->PowerState = s.PowerState;
        BatteryStatus->Capacity = s.CapacityMwh;
        BatteryStatus->Voltage = s.VoltageMv;
        BatteryStatus->Rate = s.RateMw;
        return STATUS_SUCCESS;
    }
    ULONGLONG now = KeQueryInterruptTime();
    if (!c->Sample.Valid || (now - c->Sample.Timestamp100ns) >= 5000000ULL) {
        if (ReadHardwareSampleLocked(c, &s))
            c->Sample = s;
    }
    s = c->Sample;
    KeReleaseMutex(&c->Lock, FALSE);

    if (!s.Valid)
        return STATUS_DEVICE_NOT_READY;
    BatteryStatus->PowerState = s.PowerState;
    BatteryStatus->Capacity = s.CapacityMwh;
    BatteryStatus->Voltage = s.VoltageMv;
    BatteryStatus->Rate = s.RateMw;
    return STATUS_SUCCESS;
}

static NTSTATUS BattSetStatusNotify(_In_ PVOID Context, _In_ ULONG BatteryTag, _In_ PBATTERY_NOTIFY BatteryNotify)
{
    PBATT_CTX c = (PBATT_CTX)Context;
    if (BatteryTag != 1)
        return STATUS_NO_SUCH_DEVICE;
    KeWaitForSingleObject(&c->Lock, Executive, KernelMode, FALSE, NULL);
    c->Notify = *BatteryNotify;
    c->NotifyEnabled = TRUE;
    KeReleaseMutex(&c->Lock, FALSE);
    return STATUS_SUCCESS;
}

static NTSTATUS BattDisableStatusNotify(_In_ PVOID Context)
{
    PBATT_CTX c = (PBATT_CTX)Context;
    KeWaitForSingleObject(&c->Lock, Executive, KernelMode, FALSE, NULL);
    c->NotifyEnabled = FALSE;
    KeReleaseMutex(&c->Lock, FALSE);
    return STATUS_SUCCESS;
}

static NTSTATUS BattSetInformation(_In_ PVOID Context, _In_ ULONG BatteryTag, _In_ BATTERY_SET_INFORMATION_LEVEL Level,
                                   _In_opt_ PVOID Buffer)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(BatteryTag);
    UNREFERENCED_PARAMETER(Level);
    UNREFERENCED_PARAMETER(Buffer);
    return STATUS_NOT_SUPPORTED;
}

/* ---- KMDF Callbacks ---- */
EVT_WDF_TIMER BattTimerTick;

#include "rtcclock.h"

VOID BattTimerTick(_In_ WDFTIMER Timer)
{
    PBATT_CTX c = GetBattCtx(WdfTimerGetParentObject(Timer));
    if (!InterlockedCompareExchange(&c->Running, 1, 1))
        return;

    static ULONG ticks;
    if (++ticks % (60000 / UMI_POLL_MS) == 0) /* once a minute */
        RtcClock(c, FALSE);

    BOOLEAN notify = FALSE;
    UMI_BATT_SAMPLE prev, cur;

    KeWaitForSingleObject(&c->Lock, Executive, KernelMode, FALSE, NULL);
    prev = c->Sample;
    BOOLEAN ok = ReadHardwareSampleLocked(c, &cur);
    if (ok) {
        c->Sample = cur;
        if (!prev.Valid || prev.PowerState != cur.PowerState || prev.SocPercent != cur.SocPercent) {
            notify = TRUE;
        } else if (c->NotifyEnabled) {
            if ((cur.PowerState != c->Notify.PowerState) || (cur.CapacityMwh < c->Notify.LowCapacity) ||
                (cur.CapacityMwh > c->Notify.HighCapacity)) {
                notify = TRUE;
            }
        }
    }
    KeReleaseMutex(&c->Lock, FALSE);

    if (ok && (notify || (c->Ticks % 15) == 0)) {
        BattLog("batt: soc=%u%%(raw=%02x/%02x) V=%umV I=%dmA rate=%dmW T=%u usb=%u chg=%02x/%02x ps=0x%x\n",
                cur.SocPercent, cur.CapRaw0, cur.CapRaw1, cur.VoltageMv, cur.CurrentMa, cur.RateMw, cur.TempTenthK,
                cur.UsbOnline ? 1u : 0u, cur.ChgStat1, cur.ChgStat2, cur.PowerState);
    }
    c->Ticks++;

    if (notify && c->ClassData)
        BatteryClassStatusNotify(c->ClassData);

    if (InterlockedCompareExchange(&c->Running, 1, 1))
        WdfTimerStart(Timer, WDF_REL_TIMEOUT_IN_MS(UMI_POLL_MS));
}

EVT_WDFDEVICE_WDM_IRP_PREPROCESS BattPreprocessIoctl;

NTSTATUS BattPreprocessIoctl(_In_ WDFDEVICE Device, _Inout_ PIRP Irp)
{
    PBATT_CTX c = GetBattCtx(Device);
    if (c->ClassData) {
        NTSTATUS st = BatteryClassIoctl(c->ClassData, Irp);
        if (st != STATUS_NOT_SUPPORTED)
            return st;
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return WdfDeviceWdmDispatchPreprocessedIrp(Device, Irp);
}

EVT_WDF_DEVICE_PREPARE_HARDWARE BattPrepareHardware;

NTSTATUS BattPrepareHardware(_In_ WDFDEVICE Device, _In_ WDFCMRESLIST Raw, _In_ WDFCMRESLIST Tr)
{
    UNREFERENCED_PARAMETER(Raw);
    UNREFERENCED_PARAMETER(Tr);
    PBATT_CTX c = GetBattCtx(Device);
    BattLogInit();
    BattLog("=== UMI Battery KMDF v1.2.0.16 (USB-PD Sink + Ext 5V Boost GPIO12 + OTG + VCONN) PrepareHardware ===\n");

    NTSTATUS st = SpmiInit(c);
    if (!NT_SUCCESS(st)) {
        BattLog("batt: SpmiInit failed 0x%x\n", (ULONG)st);
        return st;
    }

    RtcClock(c, TRUE);

    UMI_BATT_SAMPLE s;
    KeWaitForSingleObject(&c->Lock, Executive, KernelMode, FALSE, NULL);
    if (ReadHardwareSampleLocked(c, &s)) {
        c->Sample = s;
        BattLog("batt: initial soc=%u%%(raw=%02x/%02x) V=%umV I=%dmA rate=%dmW T=%u usb=%u chg=%02x/%02x ps=0x%x\n",
                s.SocPercent, s.CapRaw0, s.CapRaw1, s.VoltageMv, s.CurrentMa, s.RateMw, s.TempTenthK,
                s.UsbOnline ? 1u : 0u, s.ChgStat1, s.ChgStat2, s.PowerState);
    }
    KeReleaseMutex(&c->Lock, FALSE);

    BATTERY_MINIPORT_INFO binfo;
    RtlZeroMemory(&binfo, sizeof(binfo));
    binfo.MajorVersion = BATTERY_CLASS_MAJOR_VERSION;
    binfo.MinorVersion = BATTERY_CLASS_MINOR_VERSION;
    binfo.Context = c;
    binfo.QueryTag = BattQueryTag;
    binfo.QueryInformation = BattQueryInformation;
    binfo.SetInformation = BattSetInformation;
    binfo.QueryStatus = BattQueryStatus;
    binfo.SetStatusNotify = BattSetStatusNotify;
    binfo.DisableStatusNotify = BattDisableStatusNotify;
    binfo.Pdo = WdfDeviceWdmGetPhysicalDevice(Device);
    binfo.DeviceName = NULL;

    st = BatteryClassInitializeDevice(&binfo, &c->ClassData);
    BattLog("batt: BatteryClassInitializeDevice st=0x%x\n", (ULONG)st);
    if (!NT_SUCCESS(st)) {
        SpmiClose();
        return st;
    }
    return STATUS_SUCCESS;
}

EVT_WDF_DEVICE_RELEASE_HARDWARE BattReleaseHardware;

NTSTATUS BattReleaseHardware(_In_ WDFDEVICE Device, _In_ WDFCMRESLIST Tr)
{
    UNREFERENCED_PARAMETER(Tr);
    PBATT_CTX c = GetBattCtx(Device);
    InterlockedExchange(&c->Running, 0);
    WdfTimerStop(c->Timer, TRUE);
    PVOID cd = c->ClassData;
    c->ClassData = NULL;
    if (cd)
        BatteryClassUnload(cd);
    if (c->SystemRequired) {
        PoUnregisterSystemState(c->SystemRequired);
        c->SystemRequired = NULL;
    }
    SpmiClose();
    return STATUS_SUCCESS;
}

EVT_WDF_DEVICE_D0_ENTRY BattD0Entry;

NTSTATUS BattD0Entry(_In_ WDFDEVICE Device, _In_ WDF_POWER_DEVICE_STATE Prev)
{
    UNREFERENCED_PARAMETER(Prev);
    PBATT_CTX c = GetBattCtx(Device);
    /* The system stays out of the deepest standby (the phone hard-resets there); the display still turns off. Was in
     * qcbuttons8250. */
    if (!c->SystemRequired)
        c->SystemRequired = PoRegisterSystemState(NULL, ES_SYSTEM_REQUIRED | ES_CONTINUOUS);
    InterlockedExchange(&c->Running, 1);
    WdfTimerStart(c->Timer, WDF_REL_TIMEOUT_IN_MS(UMI_POLL_MS));
    return STATUS_SUCCESS;
}

EVT_WDF_DEVICE_D0_EXIT BattD0Exit;

NTSTATUS BattD0Exit(_In_ WDFDEVICE Device, _In_ WDF_POWER_DEVICE_STATE Next)
{
    UNREFERENCED_PARAMETER(Next);
    PBATT_CTX c = GetBattCtx(Device);
    InterlockedExchange(&c->Running, 0);
    WdfTimerStop(c->Timer, TRUE);
    return STATUS_SUCCESS;
}

EVT_WDF_DRIVER_DEVICE_ADD BattDeviceAdd;

NTSTATUS BattDeviceAdd(_In_ WDFDRIVER Driver, _Inout_ PWDFDEVICE_INIT DeviceInit)
{
    UNREFERENCED_PARAMETER(Driver);
    WdfDeviceInitSetDeviceType(DeviceInit, FILE_DEVICE_BATTERY);
    WdfDeviceInitSetIoType(DeviceInit, WdfDeviceIoBuffered);

    NTSTATUS st =
        WdfDeviceInitAssignWdmIrpPreprocessCallback(DeviceInit, BattPreprocessIoctl, IRP_MJ_DEVICE_CONTROL, NULL, 0);
    if (!NT_SUCCESS(st))
        return st;

    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = BattPrepareHardware;
    pnp.EvtDeviceReleaseHardware = BattReleaseHardware;
    pnp.EvtDeviceD0Entry = BattD0Entry;
    pnp.EvtDeviceD0Exit = BattD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);

    WDF_OBJECT_ATTRIBUTES attr;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, BATT_CTX);
    attr.ExecutionLevel = WdfExecutionLevelPassive;

    WDFDEVICE device;
    st = WdfDeviceCreate(&DeviceInit, &attr, &device);
    if (!NT_SUCCESS(st))
        return st;

    PBATT_CTX c = GetBattCtx(device);
    RtlZeroMemory(c, sizeof(*c));
    c->Device = device;
    c->ApidFgSoc = SPMI_NO_APID;
    c->ApidFgBat = SPMI_NO_APID;
    c->ApidFgAdc = SPMI_NO_APID;
    c->ApidChg = SPMI_NO_APID;
    c->ApidDcdc = SPMI_NO_APID;
    c->ApidUsbin = SPMI_NO_APID;
    c->ApidTypec = SPMI_NO_APID;
    c->ApidMisc = SPMI_NO_APID;
    KeInitializeMutex(&c->Lock, 0);

    WDF_TIMER_CONFIG tc;
    WDF_TIMER_CONFIG_INIT(&tc, BattTimerTick);
    tc.AutomaticSerialization = FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = device;
    attr.ExecutionLevel = WdfExecutionLevelPassive;
    return WdfTimerCreate(&tc, &attr, &c->Timer);
}

NTSTATUS DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG cfg;
    WDF_DRIVER_CONFIG_INIT(&cfg, BattDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}
