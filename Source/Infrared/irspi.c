/* irspi.sys - infrared transmitter of the Xiaomi Mi 10, the counterpart of Android's ir-spi driver.
 * The infrared LED hangs on the data line of serial engine 2 of QUPv3 wrapper 0 (SPI, GPIO 116). The signal, carrier
 * included, is sent as a plain bit stream at 1.92 MHz. Interface: IOCTL_IR_TRANSMIT and friends from Microsoft's
 * irclass_ioctl.h. The clocks of the engine are switched on by the UEFI (UmiBusDxe); the ACPI entry exists only there. */
#include <ntddk.h>
#include <wdf.h>
#include <initguid.h>
#include <irclass_ioctl.h>

/* {5D0C7A3B-6A0E-4F0B-9B57-3C1F6E8250A1} */
DEFINE_GUID(GUID_DEVINTERFACE_IRSPI, 0x5d0c7a3b, 0x6a0e, 0x4f0b, 0x9b, 0x57, 0x3c, 0x1f, 0x6e, 0x82, 0x50, 0xa1);

#define SAMPLES_PER_MS  1920u        /* 19.2 MHz / 10 */
#define MAX_US          500000u      /* longest signal: half a second */
#define MIN_PERIOD      17u          /* carrier period in us: 59 kHz ... */
#define MAX_PERIOD      50u          /* ... 20 kHz */
#define PIN_CFG         0x0F974000u  /* TLMM, GPIO 116 */
#define PIN_SPI         0x084u       /* function 1 (qup2), 6 mA, no pull */
#define PIN_IDLE        0x001u       /* input, pulled down: LED off */

#define SE_CGC_CTRL     0x028
#define SE_OUTPUT_CTRL  0x024
#define SE_FORCE_DEF    0x020
#define SE_M_CLK_CFG    0x048
#define SE_FIFO_DISABLE 0x064
#define SE_FW_REVISION  0x068
#define SE_CLK_SEL      0x07C
#define SE_CPHA         0x224
#define SE_LOOPBACK     0x22C
#define SE_CPOL         0x230
#define SE_OUTPUT_INV   0x24C
#define SE_DEMUX_SEL    0x250
#define SE_BYTE_GRAN    0x254
#define SE_DMA_MODE     0x258
#define SE_TRANS_CFG    0x25C
#define SE_TX_PACK0     0x260
#define SE_TX_PACK1     0x264
#define SE_WORD_LEN     0x268
#define SE_TX_LEN       0x26C
#define SE_DELAYS       0x278
#define SE_M_CMD0       0x600
#define SE_M_CMD_CTRL   0x604
#define SE_M_IRQ_STATUS 0x610
#define SE_M_IRQ_EN     0x614
#define SE_M_IRQ_CLEAR  0x618
#define SE_TX_FIFO      0x700
#define SE_TX_WATERMARK 0x80C
#define SE_GSI_EVENT_EN 0xE18
#define SE_IRQ_EN       0xE1C
#define SE_HW_PARAM_0   0xE24
#define CMD_TX_ONLY     (1u << 27)
#define CMD_ABORT       0x02u
#define IRQ_DONE        0x00000001u
#define IRQ_ERRORS      0x0000000Eu  /* overrun, illegal command, command failure */
#define IRQ_ABORT       0x00000020u
#define IRQ_WATERMARK   0x40000000u

typedef struct {
    PUCHAR Se;
    SIZE_T SeLength;
    PULONG Pin;
    WDFINTERRUPT Interrupt;
    KEVENT Done;
    const ULONG *Words; /* what is still to be sent, owned by the interrupt while a signal runs */
    ULONG Left, Status, Room;
} IR_CTX, *PIR_CTX;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(IR_CTX, Ctx)

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD EvtDeviceAdd;
static EVT_WDF_DEVICE_PREPARE_HARDWARE EvtPrepare;
static EVT_WDF_DEVICE_RELEASE_HARDWARE EvtRelease;
static EVT_WDF_DEVICE_D0_ENTRY EvtD0Entry;
static EVT_WDF_DEVICE_D0_EXIT EvtD0Exit;
static EVT_WDF_INTERRUPT_ISR EvtIsr;
static EVT_WDF_INTERRUPT_DPC EvtDpc;
static EVT_WDF_INTERRUPT_ENABLE EvtIrqOn;
static EVT_WDF_INTERRUPT_DISABLE EvtIrqOff;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL EvtIoctl;

static ULONG Rd(PIR_CTX c, ULONG reg) { return READ_REGISTER_ULONG((PULONG)(c->Se + reg)); }
static VOID Wr(PIR_CTX c, ULONG reg, ULONG v) { WRITE_REGISTER_ULONG((PULONG)(c->Se + reg), v); }

static BOOLEAN EvtIsr(WDFINTERRUPT intr, ULONG message)
{
    PIR_CTX c = Ctx(WdfInterruptGetDevice(intr));
    ULONG st = Rd(c, SE_M_IRQ_STATUS) & Rd(c, SE_M_IRQ_EN);
    UNREFERENCED_PARAMETER(message);
    if (!st)
        return FALSE;
    if (st & IRQ_WATERMARK) {
        for (ULONG i = 0; i < c->Room && c->Left; i++, c->Left--)
            Wr(c, SE_TX_FIFO, *c->Words++);
        if (!c->Left)
            Wr(c, SE_TX_WATERMARK, 0);
    }
    Wr(c, SE_M_IRQ_CLEAR, st);
    if (st & ~IRQ_WATERMARK) {
        c->Status |= st;
        Wr(c, SE_TX_WATERMARK, 0);
        WdfInterruptQueueDpcForIsr(intr);
    }
    return TRUE;
}

static VOID EvtDpc(WDFINTERRUPT intr, WDFOBJECT dev)
{
    UNREFERENCED_PARAMETER(intr);
    KeSetEvent(&Ctx((WDFDEVICE)dev)->Done, IO_NO_INCREMENT, FALSE);
}

static NTSTATUS EvtIrqOn(WDFINTERRUPT intr, WDFDEVICE dev)
{
    UNREFERENCED_PARAMETER(intr);
    Wr(Ctx(dev), SE_M_IRQ_CLEAR, ~0u);
    Wr(Ctx(dev), SE_M_IRQ_EN, IRQ_DONE | IRQ_ERRORS | IRQ_ABORT | IRQ_WATERMARK);
    return STATUS_SUCCESS;
}

static NTSTATUS EvtIrqOff(WDFINTERRUPT intr, WDFDEVICE dev)
{
    UNREFERENCED_PARAMETER(intr);
    Wr(Ctx(dev), SE_M_IRQ_EN, 0);
    return STATUS_SUCCESS;
}

/* Sends the bit stream. The LED is connected to the engine only while a signal runs. */
static NTSTATUS Send(PIR_CTX c, const ULONG *words, ULONG count)
{
    LARGE_INTEGER wait;
    NTSTATUS st;
    ULONG status;
    WdfInterruptAcquireLock(c->Interrupt);
    c->Words = words;
    c->Left = count;
    c->Status = 0;
    KeClearEvent(&c->Done);
    Wr(c, SE_M_IRQ_CLEAR, ~0u);
    WRITE_REGISTER_ULONG(c->Pin, PIN_SPI);
    Wr(c, SE_TX_LEN, count);
    Wr(c, SE_M_CMD0, CMD_TX_ONLY);
    Wr(c, SE_TX_WATERMARK, 8);
    WdfInterruptReleaseLock(c->Interrupt);

    wait.QuadPart = -10000LL * ((LONGLONG)count * 32 / SAMPLES_PER_MS + 200);
    st = KeWaitForSingleObject(&c->Done, Executive, KernelMode, FALSE, &wait);
    WRITE_REGISTER_ULONG(c->Pin, PIN_IDLE);
    if (st == STATUS_TIMEOUT) {
        Wr(c, SE_M_CMD_CTRL, CMD_ABORT);
        wait.QuadPart = -10000LL * 50;
        KeWaitForSingleObject(&c->Done, Executive, KernelMode, FALSE, &wait);
    }
    WdfInterruptAcquireLock(c->Interrupt);
    status = c->Status;
    count = c->Left;
    c->Left = 0;
    c->Words = NULL;
    WdfInterruptReleaseLock(c->Interrupt);
    DbgPrint("irspi: result %08x, engine %08x, not sent %u\n", st, status, count);
    return st == STATUS_SUCCESS && status == IRQ_DONE && !count ? STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR;
}

/* One value: microseconds, positive = light with carrier, negative = pause. words = NULL only counts. */
static BOOLEAN AddPulse(ULONG *words, ULONG *pos, ULONG *us, LONG value, ULONG period)
{
    ULONG len = value < 0 ? 0u - (ULONG)value : (ULONG)value, first, last, cycle = period * SAMPLES_PER_MS;
    if (len > MAX_US || *us + len > MAX_US)
        return FALSE;
    first = (ULONG)((ULONG64)*us * SAMPLES_PER_MS / 1000);
    *us += len;
    last = (ULONG)((ULONG64)*us * SAMPLES_PER_MS / 1000);
    if (words && value > 0)
        for (ULONG i = first; i < last; i++)
            if ((ULONG)((ULONG64)(i - first) * 1000 % cycle) < cycle / 3) /* light for a third of the period */
                words[i / 32] |= 0x80000000u >> (i % 32);
    *pos = last;
    return TRUE;
}

/* The data is a chain of chunks; every offset and size comes from a program and is checked. */
static NTSTATUS Walk(const UCHAR *buf, size_t size, ULONG *words, ULONG *samples, ULONG period)
{
    size_t at = 0;
    ULONG us = 0, chunks = 0;
    const size_t head = FIELD_OFFSET(IR_TRANSMIT_CHUNK, Data);
    *samples = 0;
    for (;;) {
        IR_TRANSMIT_CHUNK h;
        if (size < head || at > size - head || ++chunks > 64)
            return STATUS_INVALID_PARAMETER;
        RtlCopyMemory(&h, buf + at, head);
        if (h.ByteCount % sizeof(LONG) || h.ByteCount > size - head - at || h.RepeatCount > 64)
            return STATUS_INVALID_PARAMETER;
        for (ULONG_PTR r = 0; r < (h.RepeatCount ? h.RepeatCount : 1); r++)
            for (ULONG_PTR i = 0; i < h.ByteCount; i += sizeof(LONG)) {
                LONG v;
                RtlCopyMemory(&v, buf + at + head + i, sizeof(v));
                if (!AddPulse(words, samples, &us, v, period))
                    return STATUS_INVALID_PARAMETER;
            }
        if (!h.OffsetToNextChunk)
            return *samples ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
        if (h.OffsetToNextChunk < h.ByteCount || h.OffsetToNextChunk > size - head - at)
            return STATUS_INVALID_PARAMETER;
        at += head + h.OffsetToNextChunk; /* counted from the Data member */
    }
}

static NTSTATUS Transmit(PIR_CTX c, WDFREQUEST r, size_t in_len, size_t out_len)
{
    IR_TRANSMIT_PARAMS par, *p;
    PVOID user;
    PUCHAR data;
    ULONG samples = 0, check = 0, count;
    ULONG *words;
    NTSTATUS st = WdfRequestRetrieveInputBuffer(r, sizeof(*p), (PVOID *)&p, NULL);
    if (!NT_SUCCESS(st))
        return st;
    UNREFERENCED_PARAMETER(in_len);
    par = *p;
    if ((par.Flags & (TRANSMIT_FLAGS_DC_MODE | TRANSMIT_FLAGS_PULSE_MODE)) || par.CarrierPeriod < MIN_PERIOD ||
        par.CarrierPeriod > MAX_PERIOD || !(par.TransmitPortMask & 1) || out_len > 65536)
        return STATUS_INVALID_PARAMETER;
    st = WdfRequestRetrieveOutputBuffer(r, sizeof(IR_TRANSMIT_CHUNK), &user, NULL);
    if (!NT_SUCCESS(st))
        return st;
    data = ExAllocatePool2(POOL_FLAG_NON_PAGED, out_len, 'psri');
    if (!data)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyMemory(data, user, out_len); /* the program could change its buffer meanwhile */
    st = Walk(data, out_len, NULL, &samples, (ULONG)par.CarrierPeriod);
    if (NT_SUCCESS(st)) {
        count = (samples + 31) / 32 + 2; /* ends with the LED off */
        words = ExAllocatePool2(POOL_FLAG_NON_PAGED, count * sizeof(ULONG), 'psri');
        if (words) {
            Walk(data, out_len, words, &check, (ULONG)par.CarrierPeriod);
            st = Send(c, words, count);
            ExFreePoolWithTag(words, 'psri');
        } else
            st = STATUS_INSUFFICIENT_RESOURCES;
    }
    ExFreePoolWithTag(data, 'psri');
    return st;
}

static VOID EvtIoctl(WDFQUEUE q, WDFREQUEST r, size_t out_len, size_t in_len, ULONG code)
{
    PIR_CTX c = Ctx(WdfIoQueueGetDevice(q));
    PVOID p;
    size_t done = 0;
    NTSTATUS st;
    switch (code) {
    case IOCTL_IR_TRANSMIT:
        st = Transmit(c, r, in_len, out_len);
        break;
    case IOCTL_IR_GET_DEV_CAPS:
        st = WdfRequestRetrieveOutputBuffer(r, sizeof(IR_DEV_CAPS_V1), &p, NULL);
        if (NT_SUCCESS(st)) {
            PIR_DEV_CAPS_V1 caps = p;
            RtlZeroMemory(caps, sizeof(*caps));
            caps->ProtocolVersion = DEV_CAPS_PROTOCOL_VERSION_V1;
            caps->NumTransmitPorts = 1;
            done = sizeof(*caps);
        }
        break;
    case IOCTL_IR_GET_EMITTERS:
        st = WdfRequestRetrieveOutputBuffer(r, sizeof(ULONG), &p, NULL);
        if (NT_SUCCESS(st)) {
            *(ULONG *)p = 1;
            done = sizeof(ULONG);
        }
        break;
    default:
        st = STATUS_NOT_SUPPORTED;
    }
    WdfRequestCompleteWithInformation(r, st, done);
}

static NTSTATUS EvtPrepare(WDFDEVICE dev, WDFCMRESLIST raw, WDFCMRESLIST trans)
{
    PIR_CTX c = Ctx(dev);
    PHYSICAL_ADDRESS pin;
    ULONG fw;
    UNREFERENCED_PARAMETER(raw);
    for (ULONG i = 0; i < WdfCmResourceListGetCount(trans); i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR d = WdfCmResourceListGetDescriptor(trans, i);
        if (d && d->Type == CmResourceTypeMemory && d->u.Memory.Length >= 0x1000 && !c->Se) {
            c->SeLength = d->u.Memory.Length;
            c->Se = MmMapIoSpaceEx(d->u.Memory.Start, c->SeLength, PAGE_READWRITE | PAGE_NOCACHE);
        }
    }
    if (!c->Se)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    pin.QuadPart = PIN_CFG;
    c->Pin = MmMapIoSpaceEx(pin, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    if (!c->Pin)
        return STATUS_INSUFFICIENT_RESOURCES;
    fw = Rd(c, SE_FW_REVISION);
    DbgPrint("irspi: engine firmware %08x, hardware %08x\n", fw, Rd(c, SE_HW_PARAM_0));
    if (((fw >> 8) & 0xFF) != 1 || (Rd(c, SE_FIFO_DISABLE) & 1) || ((Rd(c, SE_HW_PARAM_0) >> 24) & 0x3F) != 32 ||
        ((Rd(c, SE_HW_PARAM_0) >> 16) & 0x3F) < 16)
        return STATUS_DEVICE_CONFIGURATION_ERROR; /* not an SPI engine, or not ours to use */
    c->Room = ((Rd(c, SE_HW_PARAM_0) >> 16) & 0x3F) - 8;
    return STATUS_SUCCESS;
}

static NTSTATUS EvtRelease(WDFDEVICE dev, WDFCMRESLIST trans)
{
    PIR_CTX c = Ctx(dev);
    UNREFERENCED_PARAMETER(trans);
    if (c->Pin)
        MmUnmapIoSpace(c->Pin, 0x1000);
    if (c->Se)
        MmUnmapIoSpace(c->Se, c->SeLength);
    c->Pin = NULL;
    c->Se = NULL;
    return STATUS_SUCCESS;
}

/* SPI mode 0, 32 bits per word, highest bit first, through the FIFO: same setup as Android's spi-geni-qcom */
static NTSTATUS EvtD0Entry(WDFDEVICE dev, WDF_POWER_DEVICE_STATE from)
{
    PIR_CTX c = Ctx(dev);
    UNREFERENCED_PARAMETER(from);
    WRITE_REGISTER_ULONG(c->Pin, PIN_IDLE);
    Wr(c, SE_M_IRQ_EN, 0);
    Wr(c, SE_CGC_CTRL, Rd(c, SE_CGC_CTRL) | 0x7F);
    Wr(c, SE_OUTPUT_CTRL, 0x7F);
    Wr(c, SE_FORCE_DEF, 1);
    Wr(c, SE_IRQ_EN, 0x4);
    Wr(c, SE_DMA_MODE, Rd(c, SE_DMA_MODE) & ~1u);
    Wr(c, SE_GSI_EVENT_EN, 0);
    Wr(c, SE_CLK_SEL, 0);
    Wr(c, SE_M_CLK_CFG, 10u << 4 | 1u); /* 19.2 MHz / 10 */
    Wr(c, SE_LOOPBACK, 0);
    Wr(c, SE_CPOL, 0);
    Wr(c, SE_CPHA, 0);
    Wr(c, SE_DEMUX_SEL, 0);
    Wr(c, SE_OUTPUT_INV, 0);
    Wr(c, SE_DELAYS, 0);
    Wr(c, SE_TRANS_CFG, 0);
    Wr(c, SE_WORD_LEN, 32 - 4);
    /* bytes 3, 2, 1, 0 of a FIFO word, each from bit 7 down; the last one closes the word */
    Wr(c, SE_TX_PACK0, (31u << 5 | 0x1E) | (23u << 5 | 0x1E) << 10);
    Wr(c, SE_TX_PACK1, (15u << 5 | 0x1E) | (7u << 5 | 0x1F) << 10);
    Wr(c, SE_BYTE_GRAN, 2);
    Wr(c, SE_TX_WATERMARK, 0);
    return STATUS_SUCCESS;
}

static NTSTATUS EvtD0Exit(WDFDEVICE dev, WDF_POWER_DEVICE_STATE to)
{
    UNREFERENCED_PARAMETER(to);
    WRITE_REGISTER_ULONG(Ctx(dev)->Pin, PIN_IDLE);
    return STATUS_SUCCESS;
}

static NTSTATUS EvtDeviceAdd(WDFDRIVER drv, PWDFDEVICE_INIT init)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES a;
    WDF_IO_QUEUE_CONFIG qc;
    WDF_INTERRUPT_CONFIG ic;
    WDFDEVICE dev;
    NTSTATUS st;
    UNREFERENCED_PARAMETER(drv);
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = EvtPrepare;
    pnp.EvtDeviceReleaseHardware = EvtRelease;
    pnp.EvtDeviceD0Entry = EvtD0Entry;
    pnp.EvtDeviceD0Exit = EvtD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(init, &pnp);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a, IR_CTX);
    a.ExecutionLevel = WdfExecutionLevelPassive;
    st = WdfDeviceCreate(&init, &a, &dev);
    if (!NT_SUCCESS(st))
        return st;
    KeInitializeEvent(&Ctx(dev)->Done, NotificationEvent, FALSE);
    WDF_INTERRUPT_CONFIG_INIT(&ic, EvtIsr, EvtDpc);
    ic.EvtInterruptEnable = EvtIrqOn;
    ic.EvtInterruptDisable = EvtIrqOff;
    st = WdfInterruptCreate(dev, &ic, WDF_NO_OBJECT_ATTRIBUTES, &Ctx(dev)->Interrupt);
    if (!NT_SUCCESS(st))
        return st;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&qc, WdfIoQueueDispatchSequential);
    qc.EvtIoDeviceControl = EvtIoctl;
    st = WdfIoQueueCreate(dev, &qc, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (!NT_SUCCESS(st))
        return st;
    return WdfDeviceCreateDeviceInterface(dev, &GUID_DEVINTERFACE_IRSPI, NULL);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg)
{
    WDF_DRIVER_CONFIG cfg;
    WDF_DRIVER_CONFIG_INIT(&cfg, EvtDeviceAdd);
    return WdfDriverCreate(drv, reg, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}
