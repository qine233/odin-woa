#!/usr/bin/env python3
"""Decode the ACPI resource template of \_SB.GPU0._CRS out of DSDT.dsl and print descriptors."""
import re, sys

path = sys.argv[1] if len(sys.argv) > 1 else "DSDT.dsl"
start = int(sys.argv[2]) if len(sys.argv) > 2 else 11044
end = int(sys.argv[3]) if len(sys.argv) > 3 else 11110

txt = open(path, encoding="utf-8", errors="replace").read().splitlines()
block = "\n".join(txt[start - 1:end])
# grab only the hex bytes inside the Buffer ( ... ) that starts after "Name (ABUF"
m = re.search(r"Name \(ABUF.*?Buffer \(0x([0-9A-Fa-f]+)\)\s*\{(.*?)\}\)", block, re.S)
if not m:
    sys.exit("ABUF buffer not found")
hexbody = m.group(2)
vals = [int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{2})", hexbody)]
print("total bytes = %d (declared 0x%s)" % (len(vals), m.group(1)))

i = 0
n = 0
while i < len(vals):
    tag = vals[i]
    if tag & 0x80:  # large item
        if i + 2 >= len(vals):
            break
        ln = vals[i + 1] | (vals[i + 2] << 8)
        body = vals[i + 3:i + 3 + ln]
        if tag == 0x86:  # Memory32Fixed
            info = body[0]
            base = body[1] | (body[2] << 8) | (body[3] << 16) | (body[4] << 24)
            length = body[5] | (body[6] << 8) | (body[7] << 16) | (body[8] << 24)
            print("  [%2d] MEM32 base=0x%08X len=0x%X rw=%d" % (n, base, length, info & 1))
        else:
            print("  [%2d] large tag 0x%02X len=%d %s" % (n, tag, ln, " ".join("%02X" % b for b in body)))
        i += 3 + ln
    else:
        typ = (tag >> 3) & 0x0F
        ln = tag & 0x07  # small item: length in bits 0..2
        body = vals[i + 1:i + 1 + ln]
        if typ == 4:  # IRQ
            mask = body[0] | (body[1] << 8) if ln >= 2 else body[0]
            irq = [b for b in range(16) if mask & (1 << b)]
            print("  [%2d] IRQ   %s (mask 0x%04X)" % (n, irq, mask))
        elif typ == 9:  # Extended IRQ
            print("  [%2d] EXTIRQ %s" % (n, " ".join("%02X" % b for b in body)))
        elif typ == 0x0F:
            print("  [%2d] END" % n)
        else:
            print("  [%2d] small type=%X %s" % (n, typ, " ".join("%02X" % b for b in body)))
        i += 1 + ln
    n += 1
