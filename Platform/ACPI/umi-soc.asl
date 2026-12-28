/* Mi 10 connections for Qualcomm's bus drivers. The unit numbers (10, 5) are the ones the Kona INF of qci2c has settings for; the hardware behind them is the Mi 10's.
 * Connections of the reference board that the phone does not use are hidden: qci2c would touch hardware without clocks and hang the CPU (seen on the Pad 6). */
DefinitionBlock ("", "SSDT", 2, "UMI", "SOCBUS  ", 0x00000002)
{
    External (\_SB.PEP0, DeviceObj)
    External (\_SB.PSUB, StrObj)
    External (\_SB.GIO0, DeviceObj)
    External (\_SB.QGP1, DeviceObj)
    External (\_SB.I2C2, DeviceObj)
    External (\_SB.I2C4, DeviceObj)
    External (\_SB.IC12, DeviceObj)
    External (\_SB.IC16, DeviceObj)
    External (\_SB.IC17, DeviceObj)
    External (\_SB.UARD, DeviceObj)
    External (\_SB.TSC1, DeviceObj)
    Scope (\_SB.TSC1) { Name (_STA, Zero) }   /* touch controller of the reference board, uses the same pin */
    Scope (\_SB.I2C2) { Name (_STA, Zero) }
    Scope (\_SB.I2C4) { Name (_STA, Zero) }
    Scope (\_SB.IC12) { Name (_STA, Zero) }
    Scope (\_SB.IC16) { Name (_STA, Zero) }
    Scope (\_SB.IC17) { Name (_STA, Zero) }
    Scope (\_SB.UARD) { Name (_STA, Zero) }

    Scope (\_SB)
    {
        Device (IC10)   /* QUP1 SE3 = i2c@a8c000, GPIO 60/61: vibration chip AW8697 at 0x5A */
        {
            Name (_HID, "QCOM2511")
            Alias (\_SB.PSUB, _SUB)
            Name (_UID, 0x0A)
            Name (_DEP, Package () { \_SB.PEP0 })
            Name (_CCA, Zero)
            Method (_CRS, 0, NotSerialized)
            {
                Name (RBUF, ResourceTemplate ()
                {
                    Memory32Fixed (ReadWrite, 0x00A8C000, 0x00004000)
                    Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 0x184 }
                })
                Return (RBUF)
            }
        }
        Device (I2C5)   /* QUP1 SE5 = i2c@a94000, GPIO 36/37: touch controller FTS521 at 0x49. The firmware allows only DMA (GPI) on this one */
        {
            Name (_HID, "QCOM2511")
            Alias (\_SB.PSUB, _SUB)
            Name (_UID, 0x0E)   /* qci2c derives the engine for the DMA channels from this: 14 - 9 = SE5 of wrapper 1 */
            Name (_DEP, Package () { \_SB.PEP0, \_SB.QGP1 })
            Name (_CCA, Zero)
            Method (_CRS, 0, NotSerialized)
            {
                Name (RBUF, ResourceTemplate ()
                {
                    Memory32Fixed (ReadWrite, 0x00A94000, 0x00004000)
                    Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 0x186 }
                })
                Return (RBUF)
            }
        }
        Device (UTCH)   /* touchscreen: umi-touch */
        {
            Name (_HID, "UMI0003")
            Name (_UID, Zero)
            Name (_CCA, Zero)
            Name (_STA, 0x0F)
            Name (_DEP, Package () { \_SB.GIO0, \_SB.I2C5 })
            Name (_CRS, ResourceTemplate ()
            {
                I2cSerialBusV2 (0x0049, ControllerInitiated, 0x00061A80, AddressingMode7Bit, "\\_SB.I2C5", 0x00, ResourceConsumer, , Exclusive)
                GpioInt (Level, ActiveLow, Exclusive, PullUp, 0, "\\_SB.GIO0", 0, ResourceConsumer) { 39 }
                GpioIo (Exclusive, PullNone, 0, 0, IoRestrictionOutputOnly, "\\_SB.GIO0", 0, ResourceConsumer) { 38 }   /* reset, active low */
                GpioIo (Exclusive, PullNone, 0, 0, IoRestrictionOutputOnly, "\\_SB.GIO0", 0, ResourceConsumer) { 69 }   /* AVDD 3.3 V switch */
            })
        }
        Device (UHAP)   /* vibration, hall sensor, temperature: umi-haptics */
        {
            Name (_HID, "UMI000A")
            Name (_UID, Zero)
            Name (_DEP, Package () { \_SB.GIO0, \_SB.IC10 })
            Name (_CRS, ResourceTemplate ()
            {
                I2cSerialBusV2 (0x005A, ControllerInitiated, 0x00061A80, AddressingMode7Bit, "\\_SB.IC10", 0x00, ResourceConsumer, , Exclusive)
                GpioIo (Exclusive, PullNone, 0, 0, IoRestrictionOutputOnly, "\\_SB.GIO0", 0, ResourceConsumer) { 130 }   /* reset, active low */
            })
        }
    }
    /* No power entry in PEP0 (BSMD): the first access of qci2c came before the clocks were on (bus error, 2026-12-27 18:43). UmiBusDxe in the boot image switches clocks and pins on instead. */
}
