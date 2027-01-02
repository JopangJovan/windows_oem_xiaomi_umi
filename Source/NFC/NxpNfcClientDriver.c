/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * Xiaomi Mi 10: NFC chip NXP SN100T on I2C, client of Microsoft's NFC class extension (NfcCx). User-mode driver (UMDF 2).
 *
 * NfcCx speaks the NCI protocol and gives Windows the NFC functions. This driver only switches the chip on and carries the
 * packets. Our own driver, not made or supported by NXP; it only has the name NXP's client driver has in other Windows on
 * ARM packages. It never enters the chip's firmware update mode and sends no
 * settings of its own; the antenna values are the ones Android has stored in the chip. The payment part of the chip and
 * the SIM connection stay unused.
 */
#include <windows.h>
#include <devioctl.h>
#include <wdf.h>
#include <nfccx.h>
#include <gpio.h>

#ifndef STATUS_SUCCESS
#define STATUS_SUCCESS ((NTSTATUS)0)
#endif
#define ST_CONFIGURATION ((NTSTATUS)0xC0000182L) /* STATUS_DEVICE_CONFIGURATION_ERROR */
#define ST_IO            ((NTSTATUS)0xC0000185L) /* STATUS_IO_DEVICE_ERROR */

enum { PIN_ENABLE, PIN_FIRMWARE, PIN_COUNT }; /* order of the GpioIo entries in _CRS */
#define NCI_HEADER 3u
#define NCI_MAX    (NCI_HEADER + 255u)
#define IO_MS      500

typedef struct {
    WDFDEVICE Device;
    WDFIOTARGET I2c, Pin[PIN_COUNT];
    LARGE_INTEGER I2cId, PinId[PIN_COUNT];
    WDFINTERRUPT Interrupt;
    ULONG Errors, Logged;
} NFC_CTX, *PNFC_CTX;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(NFC_CTX, Ctx)

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD EvtDeviceAdd;
static EVT_WDF_DEVICE_SELF_MANAGED_IO_CLEANUP EvtDeviceCleanup;
static EVT_WDF_DEVICE_PREPARE_HARDWARE EvtPrepare;
static EVT_WDF_DEVICE_RELEASE_HARDWARE EvtRelease;
static EVT_WDF_DEVICE_D0_ENTRY EvtD0Entry;
static EVT_WDF_DEVICE_D0_ENTRY_POST_INTERRUPTS_ENABLED EvtD0Ready;
static EVT_WDF_DEVICE_D0_EXIT_PRE_INTERRUPTS_DISABLED EvtD0Leaving;
static EVT_WDF_DEVICE_D0_EXIT EvtD0Exit;
static EVT_WDF_INTERRUPT_ISR EvtIsr;
static EVT_NFC_CX_WRITE_NCI_PACKET EvtWritePacket;
static EVT_NFC_CX_DEVICE_IO_CONTROL EvtDeviceIoControl;

/* The user-mode C runtime is not linked. */
/* It would also bring this block: Windows on ARM does not load a Windows 10 DLL without it. */
ULONGLONG __security_cookie = 0x00002B992DDFA232ull;
__attribute__((used)) const IMAGE_LOAD_CONFIG_DIRECTORY64 _load_config_used = {
    .Size = sizeof(IMAGE_LOAD_CONFIG_DIRECTORY64), .SecurityCookie = (ULONGLONG)&__security_cookie};

#pragma function(memset, memcpy)
void *memset(void *d, int v, size_t n)
{
    volatile unsigned char *p = d;
    while (n--)
        *p++ = (unsigned char)v;
    return d;
}

void *memcpy(void *d, const void *s, size_t n)
{
    volatile unsigned char *p = d;
    const unsigned char *q = s;
    while (n--)
        *p++ = *q++;
    return d;
}

#define LOG_FILE L"C:\\Windows\\Temp\\NxpNfcClientDriver.log"
/* New file at every start; the first 60 lines, all errors and every power change. Packet types and lengths only, never what is on a tag */
static void Log(PNFC_CTX c, const char *text, ULONG a, ULONG b)
{
    static const char hex[] = "0123456789abcdef";
    char line[160];
    ULONG n = 0;
    DWORD done;
    if (c && ++c->Logged > 60 && !c->Errors)
        return;
    ULONG t = GetTickCount();
    for (int s = 28; s >= 0; s -= 4)
        line[n++] = hex[t >> s & 15];
    line[n++] = ' ';
    while (*text && n < 120)
        line[n++] = *text++;
    for (int v = 0; v < 2; v++) {
        line[n++] = ' ';
        for (int s = 28; s >= 0; s -= 4)
            line[n++] = hex[(v ? b : a) >> s & 15];
    }
    line[n++] = '\r';
    line[n++] = '\n';
    HANDLE f = CreateFileW(LOG_FILE, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return;
    WriteFile(f, line, n, &done, NULL);
    CloseHandle(f);
}

static NTSTATUS OpenConnection(WDFDEVICE dev, LARGE_INTEGER id, ACCESS_MASK access, WDFIOTARGET *out)
{
    /* the name reshub.h makes: the connection id as 16 hex digits */
    WCHAR name[] = L"\\\\.\\RESOURCE_HUB\\0000000000000000";
    UNICODE_STRING path = {sizeof(name) - sizeof(WCHAR), sizeof(name), name};
    WDF_IO_TARGET_OPEN_PARAMS p;
    for (int i = 0; i < 16; i++)
        name[RTL_NUMBER_OF(name) - 2 - i] = L"0123456789abcdef"[(ULONGLONG)id.QuadPart >> (4 * i) & 15];
    NTSTATUS st = WdfIoTargetCreate(dev, WDF_NO_OBJECT_ATTRIBUTES, out);
    if (!NT_SUCCESS(st))
        return st;
    WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(&p, &path, access);
    p.ShareAccess = 0;
    p.CreateDisposition = OPEN_EXISTING;
    p.FileAttributes = FILE_ATTRIBUTE_NORMAL;
    st = WdfIoTargetOpen(*out, &p);
    if (!NT_SUCCESS(st)) {
        WdfObjectDelete(*out);
        *out = NULL;
    }
    return st;
}

static NTSTATUS PinSet(PNFC_CTX c, int pin, BOOLEAN high)
{
    UCHAR v = high ? 1 : 0;
    WDF_MEMORY_DESCRIPTOR in, out;
    WDF_REQUEST_SEND_OPTIONS o;
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&in, &v, 1);
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&out, &v, 1);
    WDF_REQUEST_SEND_OPTIONS_INIT(&o, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&o, WDF_REL_TIMEOUT_IN_MS(IO_MS));
    return WdfIoTargetSendIoctlSynchronously(c->Pin[pin], NULL, IOCTL_GPIO_WRITE_PINS, &in, &out, &o, NULL);
}

static NTSTATUS BusTransfer(PNFC_CTX c, BOOLEAN write, PUCHAR data, ULONG len)
{
    WDF_MEMORY_DESCRIPTOR m;
    WDF_REQUEST_SEND_OPTIONS o;
    ULONG_PTR n = 0;
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&m, data, len);
    WDF_REQUEST_SEND_OPTIONS_INIT(&o, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&o, WDF_REL_TIMEOUT_IN_MS(IO_MS));
    NTSTATUS st = write ? WdfIoTargetSendWriteSynchronously(c->I2c, NULL, &m, NULL, &o, &n)
                        : WdfIoTargetSendReadSynchronously(c->I2c, NULL, &m, NULL, &o, &n);
    return NT_SUCCESS(st) && n != len ? ST_IO : st;
}

static VOID EvtWritePacket(WDFDEVICE dev, WDFREQUEST req)
{
    PNFC_CTX c = Ctx(dev);
    PUCHAR p = NULL;
    size_t len = 0;
    NTSTATUS st = WdfRequestRetrieveInputBuffer(req, NCI_HEADER, (PVOID *)&p, &len);
    /* a sleeping chip does not answer the first attempt, it only wakes up from it */
    for (int tries = 0; NT_SUCCESS(st) && tries < 4; tries++) {
        if (tries)
            Sleep(10);
        NTSTATUS bus = BusTransfer(c, TRUE, p, (ULONG)len);
        if (NT_SUCCESS(bus))
            break;
        if (tries == 3)
            st = bus;
    }
    Log(c, "send (packet, status)", NT_SUCCESS(st) ? (ULONG)p[0] << 16 | (ULONG)p[1] << 8 | p[2] : 0, (ULONG)st);
    WdfRequestComplete(req, st);
}

static VOID EvtDeviceIoControl(WDFDEVICE dev, WDFREQUEST req, size_t out, size_t in, ULONG code)
{
    UNREFERENCED_PARAMETER(dev);
    UNREFERENCED_PARAMETER(out);
    UNREFERENCED_PARAMETER(in);
    UNREFERENCED_PARAMETER(code);
    WdfRequestComplete(req, (NTSTATUS)0xC0000010L); /* STATUS_INVALID_DEVICE_REQUEST */
}

/* The line stays high as long as the chip has a packet. User-mode interrupts run at passive level. */
static BOOLEAN EvtIsr(WDFINTERRUPT intr, ULONG id)
{
    WDFDEVICE dev = WdfInterruptGetDevice(intr);
    PNFC_CTX c = Ctx(dev);
    UCHAR p[NCI_MAX];
    WDFMEMORY mem;
    PVOID to;
    UNREFERENCED_PARAMETER(id);

    NTSTATUS st = BusTransfer(c, FALSE, p, NCI_HEADER);
    if (NT_SUCCESS(st) && p[2])
        st = BusTransfer(c, FALSE, p + NCI_HEADER, p[2]);
    if (!NT_SUCCESS(st)) {
        c->Errors++;
        Log(c, "read failed (status, count)", (ULONG)st, c->Errors);
        Sleep(c->Errors > 20 ? 200 : 5); /* the level interrupt comes back at once */
        return TRUE;
    }
    c->Errors = 0;
    Log(c, "received (packet, first byte)", (ULONG)p[0] << 16 | (ULONG)p[1] << 8 | p[2],
        (p[0] & 0xE0) && p[2] ? p[3] : 0); /* control packets only: the first byte is the status */
    st = WdfMemoryCreate(WDF_NO_OBJECT_ATTRIBUTES, NonPagedPoolNx, 'cfnU', NCI_HEADER + p[2], &mem, &to);
    if (!NT_SUCCESS(st))
        return TRUE;
    memcpy(to, p, NCI_HEADER + p[2]);
    st = NfcCxNciReadNotification(dev, mem);
    if (!NT_SUCCESS(st))
        Log(c, "packet refused", (ULONG)st, 0);
    WdfObjectDelete(mem);
    return TRUE;
}

static NTSTATUS EvtPrepare(WDFDEVICE dev, WDFCMRESLIST raw, WDFCMRESLIST trans)
{
    PNFC_CTX c = Ctx(dev);
    ULONG i2c = 0, pins = 0;
    NTSTATUS st;
    UNREFERENCED_PARAMETER(raw);
    for (ULONG i = 0; i < WdfCmResourceListGetCount(trans); i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR d = WdfCmResourceListGetDescriptor(trans, i);
        LARGE_INTEGER id;
        if (!d || d->Type != CmResourceTypeConnection)
            continue;
        id.LowPart = d->u.Connection.IdLowPart;
        id.HighPart = (LONG)d->u.Connection.IdHighPart;
        if (d->u.Connection.Class == CM_RESOURCE_CONNECTION_CLASS_SERIAL &&
            d->u.Connection.Type == CM_RESOURCE_CONNECTION_TYPE_SERIAL_I2C) {
            c->I2cId = id;
            i2c++;
        } else if (d->u.Connection.Class == CM_RESOURCE_CONNECTION_CLASS_GPIO &&
                   d->u.Connection.Type == CM_RESOURCE_CONNECTION_TYPE_GPIO_IO && pins < PIN_COUNT)
            c->PinId[pins++] = id;
    }
    if (i2c != 1 || pins != PIN_COUNT)
        st = ST_CONFIGURATION;
    else
        st = OpenConnection(dev, c->I2cId, GENERIC_READ | GENERIC_WRITE, &c->I2c);
    for (ULONG i = 0; NT_SUCCESS(st) && i < PIN_COUNT; i++)
        st = OpenConnection(dev, c->PinId[i], GENERIC_READ | GENERIC_WRITE, &c->Pin[i]);
    Log(c, "connections (status, found)", (ULONG)st, i2c << 8 | pins);
    if (!NT_SUCCESS(st))
        return st;

    NFC_CX_RF_DISCOVERY_CONFIG rf;
    NFC_CX_RF_DISCOVERY_CONFIG_INIT(&rf);
    rf.PollConfig = NFC_CX_POLL_NFC_A | NFC_CX_POLL_NFC_B | NFC_CX_POLL_NFC_F_212 | NFC_CX_POLL_NFC_F_424 |
                    NFC_CX_POLL_NFC_15693;
    st = NfcCxSetRfDiscoveryConfig(dev, &rf);
    Log(c, "discovery settings", (ULONG)st, 0);
    return st;
}

static NTSTATUS EvtRelease(WDFDEVICE dev, WDFCMRESLIST trans)
{
    PNFC_CTX c = Ctx(dev);
    UNREFERENCED_PARAMETER(trans);
    if (c->I2c)
        WdfObjectDelete(c->I2c);
    c->I2c = NULL;
    for (int i = 0; i < PIN_COUNT; i++) {
        if (c->Pin[i])
            WdfObjectDelete(c->Pin[i]);
        c->Pin[i] = NULL;
    }
    return STATUS_SUCCESS;
}

/* on, off, on with 10 ms each and the firmware pin low: same as Android's driver */
static NTSTATUS EvtD0Entry(WDFDEVICE dev, WDF_POWER_DEVICE_STATE from)
{
    PNFC_CTX c = Ctx(dev);
    UNREFERENCED_PARAMETER(from);
    NTSTATUS st = PinSet(c, PIN_FIRMWARE, FALSE);
    for (int i = 0; NT_SUCCESS(st) && i < 3; i++) {
        st = PinSet(c, PIN_ENABLE, i != 1);
        Sleep(12);
    }
    c->Errors = 0;
    Log(NULL, "chip on", (ULONG)st, 0);
    return st;
}

static NTSTATUS EvtD0Ready(WDFDEVICE dev, WDF_POWER_DEVICE_STATE from)
{
    NFC_CX_HARDWARE_EVENT ev = {STATUS_SUCCESS, HostActionStart};
    UNREFERENCED_PARAMETER(from);
    NTSTATUS st = NfcCxHardwareEvent(dev, &ev);
    Log(NULL, "start", (ULONG)st, 0);
    return st;
}

static NTSTATUS EvtD0Leaving(WDFDEVICE dev, WDF_POWER_DEVICE_STATE to)
{
    NFC_CX_HARDWARE_EVENT ev = {STATUS_SUCCESS, HostActionStop};
    UNREFERENCED_PARAMETER(to);
    NTSTATUS st = NfcCxHardwareEvent(dev, &ev);
    Log(NULL, "stop", (ULONG)st, 0);
    return STATUS_SUCCESS;
}

static NTSTATUS EvtD0Exit(WDFDEVICE dev, WDF_POWER_DEVICE_STATE to)
{
    UNREFERENCED_PARAMETER(to);
    PinSet(Ctx(dev), PIN_ENABLE, FALSE);
    Log(NULL, "chip off", 0, 0);
    return STATUS_SUCCESS;
}

/* Not in the device's context cleanup: there the class extension's queues are already going away, and the framework
 * stops the host process (FxIoQueue::FatalError) at every removal. */
static VOID EvtDeviceCleanup(WDFDEVICE dev)
{
    (void)NfcCxDeviceDeinitialize(dev);
}

static NTSTATUS EvtDeviceAdd(WDFDRIVER drv, PWDFDEVICE_INIT init)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES a;
    WDF_INTERRUPT_CONFIG ic;
    NFC_CX_CLIENT_CONFIG cx;
    WDFDEVICE dev;
    UNREFERENCED_PARAMETER(drv);

    DeleteFileW(LOG_FILE);
    NFC_CX_CLIENT_CONFIG_INIT(&cx, NFC_CX_TRANSPORT_I2C);
    cx.EvtNfcCxWriteNciPacket = EvtWritePacket;
    cx.EvtNfcCxDeviceIoControl = EvtDeviceIoControl;
    cx.DriverFlags = NFC_CX_DRIVER_DISABLE_NFCEE_DISCOVERY | NFC_CX_DRIVER_DISABLE_HOST_CARD_EMULATION |
                     NFC_CX_DRIVER_ENABLE_EEPROM_WRITE_PROTECTION;
    NTSTATUS st = NfcCxDeviceInitConfig(init, &cx);
    if (!NT_SUCCESS(st)) {
        Log(NULL, "NfcCx settings refused", (ULONG)st, 0);
        return st;
    }
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = EvtPrepare;
    pnp.EvtDeviceReleaseHardware = EvtRelease;
    pnp.EvtDeviceD0Entry = EvtD0Entry;
    pnp.EvtDeviceD0EntryPostInterruptsEnabled = EvtD0Ready;
    pnp.EvtDeviceD0ExitPreInterruptsDisabled = EvtD0Leaving;
    pnp.EvtDeviceD0Exit = EvtD0Exit;
    pnp.EvtDeviceSelfManagedIoCleanup = EvtDeviceCleanup;
    WdfDeviceInitSetPnpPowerEventCallbacks(init, &pnp);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a, NFC_CTX);
    st = WdfDeviceCreate(&init, &a, &dev);
    if (NT_SUCCESS(st)) {
        Ctx(dev)->Device = dev;
        st = NfcCxDeviceInitialize(dev);
    }
    if (NT_SUCCESS(st)) {
        WDF_INTERRUPT_CONFIG_INIT(&ic, EvtIsr, NULL);
        ic.PassiveHandling = TRUE;
        st = WdfInterruptCreate(dev, &ic, WDF_NO_OBJECT_ATTRIBUTES, &Ctx(dev)->Interrupt);
    }
    Log(NULL, "device", (ULONG)st, 0);
    return st;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg)
{
    WDF_DRIVER_CONFIG cfg;
    WDF_DRIVER_CONFIG_INIT(&cfg, EvtDeviceAdd);
    return WdfDriverCreate(drv, reg, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}

BOOL WINAPI DllMain(HINSTANCE dll, DWORD reason, LPVOID x)
{
    UNREFERENCED_PARAMETER(x);
    if (reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(dll);
    return TRUE;
}
