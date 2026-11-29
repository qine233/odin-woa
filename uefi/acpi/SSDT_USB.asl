DefinitionBlock ("SSDT_USB.aml", "SSDT", 2, "QCOMM ", "ODINUSB ", 1)
{
    Scope (\_SB)
    {
        Device (XHCI)
        {
            Name (_HID, "PNP0D10")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (_S0W, 0x03)

            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }

            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x0A600000, 0x00100000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive, ,, ) { 0xA5 }
            })

            Device (RHUB)
            {
                Name (_ADR, Zero)
                Device (PRT1)
                {
                    Name (_ADR, One)
                    Name (_UPC, Package (0x04)
                    {
                        One,
                        0x09,
                        Zero,
                        Zero
                    })
                    Name (_PLD, Package (0x01)
                    {
                        ToPLD (
                            PLD_Revision           = 0x2,
                            PLD_IgnoreColor        = 0x1,
                            PLD_UserVisible        = 0x1,
                            PLD_Panel              = "BACK",
                            PLD_VerticalPosition   = "CENTER",
                            PLD_HorizontalPosition = "LEFT",
                            PLD_Shape              = "VERTICALRECTANGLE",
                            PLD_VerticalOffset     = 0xFFFF,
                            PLD_HorizontalOffset   = 0xFFFF)
                    })
                }
            }

            Method (_DSM, 4, NotSerialized)
            {
                If ((Arg0 == ToUUID ("ce2ee385-00e6-48cb-9f05-2edb927c4899")))
                {
                    If ((ToInteger (Arg2) == Zero))
                    {
                        If ((ToInteger (Arg1) == Zero))
                        {
                            Return (Buffer (One) { 0x1D })
                        }
                        Return (Buffer (One) { 0x01 })
                    }
                    ElseIf ((ToInteger (Arg2) == 0x02))
                    {
                        Return (Zero)
                    }
                    ElseIf ((ToInteger (Arg2) == 0x03))
                    {
                        Return (Zero)
                    }
                    ElseIf ((ToInteger (Arg2) == 0x04))
                    {
                        Return (0x02)
                    }
                }
                Return (Buffer (One) { 0x00 })
            }
        }
    }
}
