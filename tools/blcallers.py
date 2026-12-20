#!/usr/bin/env python3
"""blcallers.py <pe> <target_rva_hex...> : find direct BL callers"""
import struct, sys
path = sys.argv[1]
targets = {int(x, 16) for x in sys.argv[2:]}
d = open(path, 'rb').read()
pe = struct.unpack_from('<I', d, 0x3c)[0]
nsec = struct.unpack_from('<H', d, pe + 6)[0]
optsz = struct.unpack_from('<H', d, pe + 20)[0]
opt = pe + 24
so = opt + optsz
for i in range(nsec):
    o = so + i * 40
    name = d[o:o + 8].rstrip(b'\0').decode('latin1')
    vsz, va, rsz, roff = struct.unpack_from('<IIII', d, o + 8)
    if rsz == 0 or name not in ('.text', 'PAGE', 'NONPAGE', 'INIT'):
        continue
    for off in range(0, rsz - 3, 4):
        w = struct.unpack_from('<I', d, roff + off)[0]
        if (w & 0xFC000000) == 0x94000000:
            imm = w & 0x3FFFFFF
            if imm & 0x2000000:
                imm -= 0x4000000
            tgt = va + off + imm * 4
            if tgt in targets:
                print('%#x -> bl %#x  (%s)' % (va + off, tgt, name))
