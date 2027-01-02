/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * Xiaomi Mi 10: camera light (two LEDs on the PM8150L) as a Windows lamp (lamp.h, Windows.Devices.Lights.Lamp).
 *
 * Our own driver, not Qualcomm's. It has the name and the device id of Qualcomm's flash driver because it does the same
 * job; Qualcomm's one is a Windows lamp only together with its complete camera driver set. Continuous light for the
 * lamp, and a short flash for our camera driver (IOCTL_UMI_FLASH). Register order as recorded in Android (leds-qpnp-flash-v2, torch 0 + 1). The connection to qcspmi comes from _CRS and
 * reaches only the flash block of the PMIC (slave 5, 0xd300).
 */
#define INITGUID
#include <ntddk.h>
#include <wdf.h>
#include <lamp.h>
#define RESHUB_USE_HELPER_ROUTINES
#include <reshub.h>

/* Requests of qcspmi, see umi_battery.c; the address is only the register here */
#define IOCTL_SPMI_READ  0x85B5240Cu
#define IOCTL_SPMI_WRITE 0x85B52410u

typedef struct {
    ULONG Priority, Address, Length;
    UCHAR Data[4];
} SPMI_REQ;

#define REG_TYPE      0x04u
#define REG_SUBTYPE   0x05u
#define REG_STATUS1   0x08u
#define REG_STATUS2   0x09u
#define REG_TIMER     0x40u /* + LED */
#define REG_CURRENT   0x43u /* + LED */
#define REG_MODULE    0x46u
#define REG_IRES      0x47u
#define REG_STROBE    0x49u /* + LED */
#define REG_CHANNELS  0x4Cu
#define FLASH_TYPE    0x18u
#define TIMER_OFF     0x13u
#define STROBE_SW     0x01u
#define MODULE_ON     0x80u
#define BOTH_LEDS     0x03u
#define STEPS_MAX     12u /* 12.5 mA per step: 150 mA per LED at 100 % (Android allows 300 mA) */
/* Camera flash: 500 mA per LED (Android uses 1000), cut off by the PMIC's own timer after 0.8 s even if nothing else
 * switches it off, and not more often than every 2 s */
#define IOCTL_UMI_FLASH CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define FLASH_STEPS     40u
#define FLASH_TIMER     (0x80u | (800u / 10u - 1u))
#define FLASH_GAP       20000000ULL

typedef struct {
    WDFIOTARGET Spmi;
    BOOLEAN Lit;
    UCHAR Percent;
    ULONGLONG Flashed; /* time of the last flash */
} FLASH_CTX, *PFLASH_CTX;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(FLASH_CTX, Ctx)

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD EvtDeviceAdd;
static EVT_WDF_DEVICE_PREPARE_HARDWARE EvtPrepare;
static EVT_WDF_DEVICE_RELEASE_HARDWARE EvtRelease;
static EVT_WDF_DEVICE_D0_EXIT EvtD0Exit;
static EVT_WDF_FILE_CLEANUP EvtFileCleanup;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL EvtIoctl;

static NTSTATUS SpmiSend(PFLASH_CTX c, ULONG code, SPMI_REQ *req, ULONG req_len, UCHAR *out)
{
    WDF_MEMORY_DESCRIPTOR in_md, out_md;
    WDF_REQUEST_SEND_OPTIONS opt;
    ULONG_PTR done = 0;
    NTSTATUS st = STATUS_DEVICE_NOT_READY;
    if (!c->Spmi)
        return st;
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&in_md, req, req_len);
    if (out)
        WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&out_md, out, 1);
    WDF_REQUEST_SEND_OPTIONS_INIT(&opt, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&opt, WDF_REL_TIMEOUT_IN_MS(500));
    for (int tries = 0; tries < 3; tries++) { /* the arbiter can drop a transaction when the bus is busy */
        st = WdfIoTargetSendIoctlSynchronously(c->Spmi, NULL, code, &in_md, out ? &out_md : NULL, &opt, &done);
        if (NT_SUCCESS(st) && out && done != 1)
            st = STATUS_IO_DEVICE_ERROR;
        if (st != STATUS_UNSUCCESSFUL)
            break;
    }
    return st;
}

static NTSTATUS RegRead(PFLASH_CTX c, UCHAR reg, UCHAR *value)
{
    SPMI_REQ req = {0, reg, 1, {0}};
    return SpmiSend(c, IOCTL_SPMI_READ, &req, FIELD_OFFSET(SPMI_REQ, Data), value);
}

static NTSTATUS RegWrite(PFLASH_CTX c, UCHAR reg, UCHAR value)
{
    SPMI_REQ req = {0, reg, 1, {value}};
    return SpmiSend(c, IOCTL_SPMI_WRITE, &req, FIELD_OFFSET(SPMI_REQ, Data) + 1, NULL);
}

static NTSTATUS LampOff(PFLASH_CTX c)
{
    NTSTATUS st = RegWrite(c, REG_CHANNELS, 0), st2 = RegWrite(c, REG_MODULE, 0);
    for (UCHAR led = 0; led < 2; led++)
        RegWrite(c, REG_CURRENT + led, 0);
    c->Lit = FALSE;
    return NT_SUCCESS(st) ? st2 : st;
}

static NTSTATUS LampOn(PFLASH_CTX c)
{
    ULONG steps = (c->Percent * STEPS_MAX + 99u) / 100u;
    if (!steps)
        return LampOff(c);
    NTSTATUS st = RegWrite(c, REG_IRES, 0); /* 12.5 mA per step */
    for (UCHAR led = 0; led < 2 && NT_SUCCESS(st); led++) {
        st = RegWrite(c, REG_STROBE + led, STROBE_SW);
        if (NT_SUCCESS(st))
            st = RegWrite(c, REG_CURRENT + led, (UCHAR)(steps - 1u));
        if (NT_SUCCESS(st))
            st = RegWrite(c, REG_TIMER + led, TIMER_OFF);
    }
    if (NT_SUCCESS(st))
        st = RegWrite(c, REG_MODULE, MODULE_ON);
    if (NT_SUCCESS(st))
        st = RegWrite(c, REG_CHANNELS, BOTH_LEDS);
    if (NT_SUCCESS(st)) {
        UCHAR s1 = 0, s2 = 0;
        c->Lit = TRUE;
        RegRead(c, REG_STATUS1, &s1);
        RegRead(c, REG_STATUS2, &s2);
        DbgPrint("qccamflash: on, %u mA per LED, status %02x %02x\n", (steps * 25u) / 2u, s1, s2);
    } else {
        DbgPrint("qccamflash: PMIC error %08x\n", st);
        LampOff(c);
    }
    return st;
}

static NTSTATUS Flash(PFLASH_CTX c)
{
    ULONGLONG now = KeQueryInterruptTime();
    if (c->Flashed && now - c->Flashed < FLASH_GAP)
        return STATUS_DEVICE_BUSY;
    c->Flashed = now;
    LampOff(c); /* the timer starts when a channel is switched on */
    NTSTATUS st = RegWrite(c, REG_IRES, 0);
    for (UCHAR led = 0; led < 2 && NT_SUCCESS(st); led++) {
        st = RegWrite(c, REG_STROBE + led, STROBE_SW);
        if (NT_SUCCESS(st))
            st = RegWrite(c, REG_TIMER + led, FLASH_TIMER); /* the cut-off before the current */
        if (NT_SUCCESS(st))
            st = RegWrite(c, REG_CURRENT + led, FLASH_STEPS - 1u);
    }
    if (NT_SUCCESS(st))
        st = RegWrite(c, REG_MODULE, MODULE_ON);
    if (NT_SUCCESS(st))
        st = RegWrite(c, REG_CHANNELS, BOTH_LEDS);
    c->Lit = TRUE;
    if (!NT_SUCCESS(st))
        LampOff(c);
    return st;
}

static VOID EvtIoctl(WDFQUEUE q, WDFREQUEST r, size_t out_len, size_t in_len, ULONG code)
{
    PFLASH_CTX c = Ctx(WdfIoQueueGetDevice(q));
    PVOID p = NULL;
    size_t need = 0;
    NTSTATUS st;
    BOOLEAN set = code == IOCTL_LAMP_SET_MODE || code == IOCTL_LAMP_SET_INTENSITY_WHITE ||
                  code == IOCTL_LAMP_SET_EMITTING_LIGHT;
    UNREFERENCED_PARAMETER(in_len);

    if (code == IOCTL_UMI_FLASH) {
        UCHAR *status = NULL; /* two bytes, if asked for: the flash block's status while it is lit */
        st = Flash(c);
        if (NT_SUCCESS(st) && out_len >= 2 && NT_SUCCESS(WdfRequestRetrieveOutputBuffer(r, 2, (PVOID *)&status, NULL))) {
            RegRead(c, REG_STATUS1, &status[0]);
            RegRead(c, REG_STATUS2, &status[1]);
            WdfRequestCompleteWithInformation(r, st, 2);
            return;
        }
        WdfRequestComplete(r, st);
        return;
    }

    switch (code) {
    case IOCTL_LAMP_GET_CAPABILITIES_WHITE: need = sizeof(LAMP_CAPABILITIES_WHITE); break;
    case IOCTL_LAMP_GET_CAPABILITIES_COLOR: need = sizeof(LAMP_CAPABILITIES_COLOR); break;
    case IOCTL_LAMP_GET_MODE:
    case IOCTL_LAMP_SET_MODE: need = sizeof(LAMP_MODE); break;
    case IOCTL_LAMP_GET_INTENSITY_WHITE:
    case IOCTL_LAMP_SET_INTENSITY_WHITE: need = sizeof(LAMP_INTENSITY_WHITE); break;
    case IOCTL_LAMP_GET_EMITTING_LIGHT:
    case IOCTL_LAMP_SET_EMITTING_LIGHT: need = sizeof(BOOLEAN); break;
    default: WdfRequestComplete(r, STATUS_NOT_SUPPORTED); return;
    }
    st = set ? WdfRequestRetrieveInputBuffer(r, need, &p, NULL) : WdfRequestRetrieveOutputBuffer(r, need, &p, NULL);
    if (!NT_SUCCESS(st)) {
        WdfRequestComplete(r, st);
        return;
    }
    switch (code) {
    case IOCTL_LAMP_GET_CAPABILITIES_WHITE:
        ((LAMP_CAPABILITIES_WHITE *)p)->IsLightIntensityAdjustable = TRUE;
        break;
    case IOCTL_LAMP_GET_CAPABILITIES_COLOR: RtlZeroMemory(p, need); break;
    case IOCTL_LAMP_GET_MODE: *(LAMP_MODE *)p = LAMP_MODE_WHITE; break;
    case IOCTL_LAMP_SET_MODE:
        if (*(LAMP_MODE *)p != LAMP_MODE_WHITE)
            st = STATUS_NOT_SUPPORTED;
        break;
    case IOCTL_LAMP_GET_INTENSITY_WHITE: ((LAMP_INTENSITY_WHITE *)p)->Value = c->Percent; break;
    case IOCTL_LAMP_SET_INTENSITY_WHITE: {
        UCHAR v = ((LAMP_INTENSITY_WHITE *)p)->Value;
        if (v > 100) {
            st = STATUS_INVALID_PARAMETER;
            break;
        }
        c->Percent = v;
        if (c->Lit)
            st = LampOn(c);
        break;
    }
    case IOCTL_LAMP_GET_EMITTING_LIGHT: *(BOOLEAN *)p = c->Lit; break;
    case IOCTL_LAMP_SET_EMITTING_LIGHT: st = *(BOOLEAN *)p ? LampOn(c) : LampOff(c); break;
    }
    WdfRequestCompleteWithInformation(r, st, NT_SUCCESS(st) && !set ? need : 0);
}

/* the program that switched the light on is gone */
static VOID EvtFileCleanup(WDFFILEOBJECT f)
{
    PFLASH_CTX c = Ctx(WdfFileObjectGetDevice(f));
    if (c->Lit)
        LampOff(c);
}

static NTSTATUS EvtD0Exit(WDFDEVICE d, WDF_POWER_DEVICE_STATE to)
{
    UNREFERENCED_PARAMETER(to);
    if (Ctx(d)->Lit)
        LampOff(Ctx(d));
    return STATUS_SUCCESS;
}

static NTSTATUS EvtPrepare(WDFDEVICE d, WDFCMRESLIST raw, WDFCMRESLIST trans)
{
    PFLASH_CTX c = Ctx(d);
    WDF_IO_TARGET_OPEN_PARAMS p;
    DECLARE_UNICODE_STRING_SIZE(name, RESOURCE_HUB_PATH_SIZE);
    UCHAR type = 0, sub = 0;
    NTSTATUS st = STATUS_DEVICE_CONFIGURATION_ERROR;
    UNREFERENCED_PARAMETER(raw);
    for (ULONG i = 0; i < WdfCmResourceListGetCount(trans); i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR r = WdfCmResourceListGetDescriptor(trans, i);
        if (r->Type == CmResourceTypeConnection) {
            st = RESOURCE_HUB_CREATE_PATH_FROM_ID(&name, r->u.Connection.IdLowPart, r->u.Connection.IdHighPart);
            break;
        }
    }
    if (!NT_SUCCESS(st))
        return st;
    st = WdfIoTargetCreate(d, WDF_NO_OBJECT_ATTRIBUTES, &c->Spmi);
    if (!NT_SUCCESS(st))
        return st;
    WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(&p, &name, FILE_GENERIC_READ | FILE_GENERIC_WRITE);
    p.ShareAccess = FILE_SHARE_READ | FILE_SHARE_WRITE;
    st = WdfIoTargetOpen(c->Spmi, &p);
    if (NT_SUCCESS(st))
        st = RegRead(c, REG_TYPE, &type);
    if (NT_SUCCESS(st))
        st = RegRead(c, REG_SUBTYPE, &sub);
    DbgPrint("qccamflash: start %08x, block type %02x %02x\n", st, type, sub);
    if (NT_SUCCESS(st) && type != FLASH_TYPE)
        st = STATUS_DEVICE_CONFIGURATION_ERROR; /* never write to a block that is not the flash */
    return st;
}

static NTSTATUS EvtRelease(WDFDEVICE d, WDFCMRESLIST trans)
{
    PFLASH_CTX c = Ctx(d);
    UNREFERENCED_PARAMETER(trans);
    if (c->Spmi) {
        WdfObjectDelete(c->Spmi);
        c->Spmi = NULL;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS EvtDeviceAdd(WDFDRIVER drv, PWDFDEVICE_INIT init)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_FILEOBJECT_CONFIG file;
    WDF_OBJECT_ATTRIBUTES a;
    WDF_IO_QUEUE_CONFIG qc;
    WDFDEVICE dev;
    UNICODE_STRING ref;
    UNREFERENCED_PARAMETER(drv);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = EvtPrepare;
    pnp.EvtDeviceReleaseHardware = EvtRelease;
    pnp.EvtDeviceD0Exit = EvtD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(init, &pnp);
    WDF_FILEOBJECT_CONFIG_INIT(&file, WDF_NO_EVENT_CALLBACK, WDF_NO_EVENT_CALLBACK, EvtFileCleanup);
    WdfDeviceInitSetFileObjectConfig(init, &file, WDF_NO_OBJECT_ATTRIBUTES);
    WdfDeviceInitSetExclusive(init, TRUE); /* one owner at a time, as Windows expects from a lamp */

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a, FLASH_CTX);
    a.ExecutionLevel = WdfExecutionLevelPassive;
    a.SynchronizationScope = WdfSynchronizationScopeDevice;
    NTSTATUS st = WdfDeviceCreate(&init, &a, &dev);
    if (!NT_SUCCESS(st))
        return st;
    Ctx(dev)->Percent = 50;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&qc, WdfIoQueueDispatchSequential);
    qc.EvtIoDeviceControl = EvtIoctl;
    st = WdfIoQueueCreate(dev, &qc, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (!NT_SUCCESS(st))
        return st;
    RtlInitUnicodeString(&ref, LAMP_DEVICE_SUFFIX);
    return WdfDeviceCreateDeviceInterface(dev, &GUID_DEVINTERFACE_LAMP, &ref);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg)
{
    WDF_DRIVER_CONFIG cfg;
    WDF_DRIVER_CONFIG_INIT(&cfg, EvtDeviceAdd);
    return WdfDriverCreate(drv, reg, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}
