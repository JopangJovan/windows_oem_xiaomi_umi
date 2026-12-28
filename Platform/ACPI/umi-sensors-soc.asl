/* Replaces umi-sensors.asl: the hall sensor pin is read by the sensor driver through Windows' GPIO controller */
DefinitionBlock ("", "SSDT", 2, "XIAOMI", "UMISNS  ", 0x00000002)
{
    External (\_SB.GIO0, DeviceObj)
    Scope (\_SB)
    {
        Device (UMSN)
        {
            Name (_HID, "UMI0009")
            Name (_UID, Zero)
            Name (_STA, 0x0F)
            Name (_CRS, ResourceTemplate ()
            {
                GpioIo (Shared, PullNone, 0, 0, IoRestrictionInputOnly, "\\_SB.GIO0", 0, ResourceConsumer) { 14 }   /* hall sensor, active low */
            })
        }
    }
}
