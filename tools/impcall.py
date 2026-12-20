#!/usr/bin/env python3
"""impcall.py <pe> <iat_rva_hex...> : find IAT loads / indirect calls (raw decode, no capstone)"""
import struct, sys
path = sys.argv[1]
targets = {int(x, 16) for x in sys.argv[2:]}
d = open(path, 'rb').read()
pe = struct.unpack_from('<I', d, 0x3c)[0]
nsec = struct.unpack_from('<H', d, pe + 6)[0]
optsz = struct.unpack_from('<H', d, pe + 20)[0]
opt = pe + 24
so = opt + optsz
secs = []
for i in range(nsec):
    o = so + i * 40
    name = d[o:o + 8].rstrip(b'\0').decode('latin1')
    vsz, va, rsz, roff = struct.unpack_from('<IIII', d, o + 8)
    secs.append((name, va, vsz, roff, rsz))

def sx(v, bits):
    return v - (1 << bits) if v & (1 << (bits - 1)) else v

for name, va, vsz, roff, rsz in secs:
    if rsz == 0 or name not in ('.text', 'PAGE', 'NONPAGE', 'INIT'):
        continue
    pages = {}
    slot = {}
    for off in range(0, rsz - 3, 4):
        w = struct.unpack_from('<I', d, roff + off)[0]
        pc = va + off
        if (w & 0x9F000000) == 0x90000000:            # adrp
            immlo = (w >> 29) & 3
            immhi = (w >> 5) & 0x7FFFF
            rd = w & 31
            pages[rd] = (pc & ~0xFFF) + (sx((immhi << 2) | immlo, 21) << 12)
        elif (w & 0xFFC00000) == 0xF9400000:          # ldr xt,[xn,#imm]
            imm = ((w >> 10) & 0xFFF) * 8
            rn = (w >> 5) & 31
            rt = w & 31
            if rn in pages:
                a = pages[rn] + imm
                if a in targets:
                    print('ldr@%#x -> iat %#x (x%d)' % (pc, a, rt))
                    slot[rt] = a
                else:
                    slot.pop(rt, None)
        elif (w & 0xFFFFFC1F) == 0xD63F0000:          # blr xn
            rn = (w >> 5) & 31
            if rn in slot:
                print('BLR@%#x -> iat %#x' % (pc, slot[rn]))
