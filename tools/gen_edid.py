#!/usr/bin/env python3
"""Generate a synthetic EDID 1.4 base block for the Xiaomi MIX 4 (odin) AMOLED panel.

Windows only builds a real PnP monitor device (and therefore exposes
WmiMonitorBrightness / WmiMonitorBrightnessMethods, which is what the Settings
and Quick Settings brightness sliders talk to) when the display miniport hands
back a *valid* EDID through DxgkDdiQueryDeviceDescriptor.

The KMDOD sample's GetEdid() is a stub, so Windows fell back to
"Generic Non-PnP Monitor" -> no WMI brightness class -> no slider.
"""

import sys

def be16(v):
    """EDID manufacturer/product fields that are stored high byte first."""
    return [(v >> 8) & 0xFF, v & 0xFF]

def le16(v):
    """Detailed timing pixel clock: stored low byte first."""
    return [v & 0xFF, (v >> 8) & 0xFF]

def mfg_id(s):
    v = ((ord(s[0]) - 64) << 10) | ((ord(s[1]) - 64) << 5) | (ord(s[2]) - 64)
    return be16(v)

def descriptor(tag, text=None):
    d = [0x00, 0x00, 0x00, tag, 0x00]
    if text is None:
        d += [0x00] * 13
    else:
        t = text.encode('ascii')[:13]
        d += list(t)
        if len(t) < 13:
            d += [0x0A] + [0x20] * (12 - len(t))
    assert len(d) == 18
    return d

def range_limits(min_v, max_v, min_h, max_h, max_clk10k):
    d = [0x00, 0x00, 0x00, 0xFD, 0x00,
         min_v, max_v, min_h, max_h,
         (max_clk10k >> 8) & 0xFF, max_clk10k & 0xFF,
         0x01,                      # range limits only, no timing formula
         0x0A, 0x20, 0x20, 0x20, 0x20, 0x20]
    assert len(d) == 18
    return d

def dtd(pixclk_khz, hact, hblank, vact, vblank,
        hfp, hsw, vfp, vsw, hmm, vmm, flags=0x1E):
    clk10k = round(pixclk_khz / 10.0)
    d = []
    d += le16(clk10k)
    d += [hact & 0xFF, hblank & 0xFF,
          ((hact >> 8) & 0xF) << 4 | ((hblank >> 8) & 0xF)]
    d += [vact & 0xFF, vblank & 0xFF,
          ((vact >> 8) & 0xF) << 4 | ((vblank >> 8) & 0xF)]
    d += [hfp & 0xFF, hsw & 0xFF,
          ((vfp & 0xF) << 4) | (vsw & 0xF)]
    d += [((hfp >> 8) & 0x3) << 6 | ((hsw >> 8) & 0x3) << 4 |
          ((vfp >> 4) & 0x3) << 2 | ((vsw >> 4) & 0x3)]
    d += [hmm & 0xFF, vmm & 0xFF,
          ((hmm >> 8) & 0xF) << 4 | ((vmm >> 8) & 0xF)]
    d += [0, 0, flags]
    assert len(d) == 18, len(d)
    return d

def build():
    W, H = 1080, 2400
    # 1080x2400 @ 60Hz: htotal 1152, vtotal 2495 -> 172.45 MHz
    d = []
    d += [0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00]
    d += mfg_id("XMD")                       # 8-9  manufacturer
    d += be16(0x0003)                        # 10-11 product code
    d += [0x01, 0x00, 0x00, 0x00]            # 12-15 serial
    d += [3, 34]                             # 16-17 week 3, year 2024
    d += [1, 4]                              # 18-19 EDID 1.4
    d += [0x82]                              # 20 digital, undefined iface, 8bpc
    d += [7, 15]                             # 21-22 cm  (6.9 x 15.2)
    d += [120]                               # 23 gamma 2.20
    d += [0x0A]                              # 24 RGB color, preferred timing is DTD1
    # chromaticity, sRGB primaries
    Rx, Ry, Gx, Gy = 655, 338, 307, 614
    Bx, By, Wx, Wy = 154, 61, 320, 337
    d += [(Rx & 3) << 6 | (Ry & 3) << 4 | (Gx & 3) << 2 | (Gy & 3)]          # 25
    d += [(Bx & 3) << 6 | (By & 3) << 4 | (Wx & 3) << 2 | (Wy & 3)]          # 26
    d += [Rx >> 2, Ry >> 2, Gx >> 2, Gy >> 2,
          Bx >> 2, By >> 2, Wx >> 2, Wy >> 2]                                # 27-34
    d += [0x00, 0x00, 0x00]                  # 35-37 established timings: none
    d += [0x01, 0x01] * 8                    # 38-53 standard timings: unused
    assert len(d) == 54

    # 54-71 detailed timing descriptor (native mode)
    d += dtd(172450, W, 1152 - W, H, 2495 - H,
             hfp=40, hsw=20, vfp=8, vsw=6, hmm=68, vmm=152)
    # 72-89 range limits
    d += range_limits(40, 90, 40, 75, 1750)
    # 90-107 monitor name
    d += descriptor(0xFC, "ODIN AMOLED")
    # 108-125 product name / serial
    d += descriptor(0xFF, "ODIN00000001")
    d += [0]                                 # 126 extension block count
    d += [0]                                 # 127 checksum placeholder

    d[127] = (-sum(d[:127])) & 0xFF
    assert len(d) == 128
    assert sum(d) % 256 == 0
    return d

def emit_c(block):
    lines = []
    for i in range(0, 128, 12):
        lines.append("    " + ", ".join("0x%02X" % b for b in block[i:i + 12]) + ",")
    body = "\n".join(lines)
    return (
        "static const UCHAR g_OdinEdidBlock[128] =\n{\n%s\n};\n" % body
    )

def main():
    b = build()
    if len(sys.argv) > 1 and sys.argv[1] == "--c":
        print(emit_c(b))
    else:
        for i in range(0, 128, 16):
            print("%3d: " % i + " ".join("%02X" % x for x in b[i:i + 16]))
        print("\nchecksum ok, sum=%d" % (sum(b) % 256))

if __name__ == "__main__":
    main()
