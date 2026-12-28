/* umi-battery: uses qcspmi, so it starts after the SPMI bus. Replaces umi-battery.asl; umi-buttons.asl (which hid SPMI) is not loaded any more:
 * power and volume keys are the standard ACPI0011 device of the DSDT, through qcpmicgpio. */
DefinitionBlock ("", "SSDT", 2, "XIAOMI", "UMIBATT ", 0x00000002)
{
    External (\_SB.SPMI, DeviceObj)
    Scope (\_SB)
    {
        Device (UBAT)
        {
            Name (_HID, "UMI0006")
            Name (_UID, Zero)
            Name (_DEP, Package (One) { \_SB.SPMI })
            Name (_STA, 0x0F)
        }
    }
}
