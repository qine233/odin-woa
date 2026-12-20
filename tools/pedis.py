#!/usr/bin/env python3
"""disassemble an aarch64 PE region.  usage: pedis.py <file> <va_hex> [len_hex]"""
import sys, struct
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM

path = sys.argv[1]
va = int(sys.argv[2], 16)
n = int(sys.argv[3], 16) if len(sys.argv) > 3 else 0x200
d = open(path, 'rb').read()
pe = struct.unpack_from('<I', d, 0x3c)[0]
nsec = struct.unpack_from('<H', d, pe + 6)[0]
optsz = struct.unpack_from('<H', d, pe + 20)[0]
base = pe + 24 + optsz
secs = []
for i in range(nsec):
    o = base + 40 * i
    name = d[o:o + 8].rstrip(b'\0').decode('latin1')
    vsz, sva, rsz, roff = struct.unpack_from('<IIII', d, o + 8)
    secs.append((name, sva, vsz, roff, rsz))

off = None
for name, sva, vsz, roff, rsz in secs:
    if sva <= va < sva + max(vsz, rsz):
        off = roff + (va - sva)
        break
if off is None:
    sys.exit('bad va')
md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
md.skipdata = True
for i in md.disasm(d[off:off + n], va):
    print('%08x  %-8s %s' % (i.address, i.mnemonic, i.op_str))
