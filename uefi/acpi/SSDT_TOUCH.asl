DefinitionBlock ("SSDT_TOUCH.aml", "SSDT", 2, "XIAOMI", "ODINTS  ", 1)
{
    Scope (\_SB)
    {
        Device (TS00)
        {
            Name (_HID, "ODIN0001")
            Name (_UID, Zero)
            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }
        }
    }
}
