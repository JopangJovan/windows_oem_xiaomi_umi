/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Access to an I2C device and its GPIO pins through Windows' own controllers (SPB and GPIO class drivers, on the Mi 10
 * qci2c and qcgpio). Everything comes from the ACPI _CRS of the device. PASSIVE_LEVEL only. */
#pragma once
#define RESHUB_USE_HELPER_ROUTINES
#include <reshub.h>
#include <spb.h>
#include <gpio.h>

typedef struct {
    WDFIOTARGET I2c, Pin[4];
    ULONG PinN;
    LARGE_INTEGER I2cId, PinId[4], IntPin;
} UMI_SPB;

/* Collects the connection ids in the order of _CRS: one I2C connection, up to four GpioIo pins. */
static NTSTATUS SpbFind(UMI_SPB *s, WDFCMRESLIST trans)
{
    ULONG i2c = 0;
    RtlZeroMemory(s, sizeof(*s));
    for (ULONG i = 0; i < WdfCmResourceListGetCount(trans); i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR d = WdfCmResourceListGetDescriptor(trans, i);
        if (!d || d->Type != CmResourceTypeConnection)
            continue;
        LARGE_INTEGER id;
        id.LowPart = d->u.Connection.IdLowPart;
        id.HighPart = (LONG)d->u.Connection.IdHighPart;
        if (d->u.Connection.Class == CM_RESOURCE_CONNECTION_CLASS_SERIAL &&
            d->u.Connection.Type == CM_RESOURCE_CONNECTION_TYPE_SERIAL_I2C) {
            s->I2cId = id;
            i2c++;
        } else if (d->u.Connection.Class == CM_RESOURCE_CONNECTION_CLASS_GPIO &&
                   d->u.Connection.Type == CM_RESOURCE_CONNECTION_TYPE_GPIO_IO && s->PinN < RTL_NUMBER_OF(s->PinId))
            s->PinId[s->PinN++] = id;
    }
    return i2c == 1 ? STATUS_SUCCESS : STATUS_DEVICE_CONFIGURATION_ERROR;
}

static NTSTATUS SpbOpenOne(WDFDEVICE dev, LARGE_INTEGER id, ACCESS_MASK access, WDFIOTARGET *out)
{
    DECLARE_UNICODE_STRING_SIZE(path, RESOURCE_HUB_PATH_SIZE);
    WDF_IO_TARGET_OPEN_PARAMS p;
    NTSTATUS st = RESOURCE_HUB_CREATE_PATH_FROM_ID(&path, id.LowPart, id.HighPart);
    if (!NT_SUCCESS(st))
        return st;
    st = WdfIoTargetCreate(dev, WDF_NO_OBJECT_ATTRIBUTES, out);
    if (!NT_SUCCESS(st))
        return st;
    WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(&p, &path, access);
    p.ShareAccess = 0;
    p.CreateDisposition = FILE_OPEN;
    p.FileAttributes = FILE_ATTRIBUTE_NORMAL;
    st = WdfIoTargetOpen(*out, &p);
    if (!NT_SUCCESS(st)) {
        WdfObjectDelete(*out);
        *out = NULL;
    }
    return st;
}

static VOID SpbClose(UMI_SPB *s)
{
    if (s->I2c) {
        WdfObjectDelete(s->I2c);
        s->I2c = NULL;
    }
    for (ULONG i = 0; i < RTL_NUMBER_OF(s->Pin); i++)
        if (s->Pin[i]) {
            WdfObjectDelete(s->Pin[i]);
            s->Pin[i] = NULL;
        }
}

#define SPB_MS 500

static NTSTATUS SpbWrite(UMI_SPB *s, const UCHAR *data, ULONG len)
{
    WDF_MEMORY_DESCRIPTOR m;
    WDF_REQUEST_SEND_OPTIONS o;
    ULONG_PTR n = 0;
    if (!s->I2c)
        return STATUS_DEVICE_NOT_READY;
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&m, (PVOID)data, len);
    WDF_REQUEST_SEND_OPTIONS_INIT(&o, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&o, WDF_REL_TIMEOUT_IN_MS(SPB_MS));
    NTSTATUS st = WdfIoTargetSendWriteSynchronously(s->I2c, NULL, &m, NULL, &o, &n);
    return NT_SUCCESS(st) && n != len ? STATUS_IO_DEVICE_ERROR : st;
}

/* write, then read without a stop in between */
static NTSTATUS SpbWriteRead(UMI_SPB *s, const UCHAR *w, ULONG wn, UCHAR *r, ULONG rn)
{
    SPB_TRANSFER_LIST_AND_ENTRIES(2) seq;
    WDF_MEMORY_DESCRIPTOR m;
    WDF_REQUEST_SEND_OPTIONS o;
    ULONG_PTR n = 0;
    if (!s->I2c)
        return STATUS_DEVICE_NOT_READY;
    SPB_TRANSFER_LIST_INIT(&seq.List, 2);
    seq.List.Transfers[0] = SPB_TRANSFER_LIST_ENTRY_INIT_SIMPLE(SpbTransferDirectionToDevice, 0, (PVOID)w, wn);
    seq.List.Transfers[1] = SPB_TRANSFER_LIST_ENTRY_INIT_SIMPLE(SpbTransferDirectionFromDevice, 0, r, rn);
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&m, &seq, sizeof(seq));
    WDF_REQUEST_SEND_OPTIONS_INIT(&o, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&o, WDF_REL_TIMEOUT_IN_MS(SPB_MS));
    NTSTATUS st = WdfIoTargetSendIoctlSynchronously(s->I2c, NULL, IOCTL_SPB_EXECUTE_SEQUENCE, &m, NULL, &o, &n);
    return NT_SUCCESS(st) && n != wn + rn ? STATUS_IO_DEVICE_ERROR : st;
}

static NTSTATUS SpbPinSet(UMI_SPB *s, ULONG i, BOOLEAN high)
{
    UCHAR v = high ? 1 : 0;
    WDF_MEMORY_DESCRIPTOR in, out;
    WDF_REQUEST_SEND_OPTIONS o;
    if (i >= RTL_NUMBER_OF(s->Pin) || !s->Pin[i])
        return STATUS_DEVICE_NOT_READY;
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&in, &v, 1);
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&out, &v, 1);
    WDF_REQUEST_SEND_OPTIONS_INIT(&o, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&o, WDF_REL_TIMEOUT_IN_MS(SPB_MS));
    return WdfIoTargetSendIoctlSynchronously(s->Pin[i], NULL, IOCTL_GPIO_WRITE_PINS, &in, &out, &o, NULL);
}

static NTSTATUS SpbPinGet(UMI_SPB *s, ULONG i, BOOLEAN *high)
{
    UCHAR v = 0;
    WDF_MEMORY_DESCRIPTOR out;
    WDF_REQUEST_SEND_OPTIONS o;
    if (i >= RTL_NUMBER_OF(s->Pin) || !s->Pin[i])
        return STATUS_DEVICE_NOT_READY;
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&out, &v, 1);
    WDF_REQUEST_SEND_OPTIONS_INIT(&o, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&o, WDF_REL_TIMEOUT_IN_MS(SPB_MS));
    NTSTATUS st = WdfIoTargetSendIoctlSynchronously(s->Pin[i], NULL, IOCTL_GPIO_READ_PINS, NULL, &out, &o, NULL);
    if (NT_SUCCESS(st))
        *high = (v & 1) != 0;
    return st;
}
