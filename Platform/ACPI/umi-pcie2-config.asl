DefinitionBlock ("", "SSDT", 2, "UMI", "PCIE2CFG", 1)
{
    Scope (\_SB)
    {
        Device (MCF2)
        {
            Name (_HID, EisaId ("PNP0C02"))
            Name (_UID, "UMI PCIe2 configuration")
            Name (_CRS, ResourceTemplate () { Memory32Fixed (ReadWrite, 0x64000000, 0x00200000) })
        }
    }
}
