#!/usr/bin/env python3
"""generic ARM64 PE constant finder.

usage: pecode.py <file> <const> [--code] 
  prints code sites materialising <const> (movz+movk) and data hits with xref-less note
usage: pecode.py <file> --sec      (list sections)
"""
import sys, struct
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM

path = sys.argv[1]
d = open(path, 'rb').read()
pe = struct.unpack_from('<I', d, 0x3c)[0]
nsec = struct.unpack_from('<H', d, pe + 6)[0]
optsz = struct.unpack_from('<H', d, pe + 20)[0]
base = pe + 24 + optsz
secs = []
for i in range(nsec):
    o = base + 40 * i
    name = d[o:o + 8].rstrip(b'\0').decode('latin1')
    vsz, va, rsz, roff = struct.unpack_from('<IIII', d, o + 8)
    secs.append((name, va, vsz, roff, rsz))

def va2off(va):
    for n, sva, vsz, roff, rsz in secs:
        if sva <= va < sva + max(vsz, rsz):
            return roff + (va - sva)
    return None

def off2va(o):
    for n, sva, vsz, roff, rsz in secs:
        if roff <= o < roff + rsz:
            return sva + (o - roff), n
    return None, None

if sys.argv[2] == '--sec':
    for s in secs:
        print('%-10s va %08x vsz %08x off %08x rsz %08x' % s)
    sys.exit()

want = int(sys.argv[2], 0)
lo, hi = want & 0xffff, (want >> 16) & 0xffff
md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
print('const %08x lo=%04x hi=%04x in %s' % (want, lo, hi, path))
for name, sva, vsz, roff, rsz in secs:
    if not (name.startswith('.text') or name in ('PAGE', 'INIT', '.pdata')):
        continue
    code = d[roff:roff + min(vsz, rsz)]
    ins = list(md.disasm(code, sva))
    for i, a in enumerate(ins):
        if a.mnemonic not in ('mov', 'movz') or not a.op_str.startswith('w'):
            continue
        try:
            reg, imm = a.op_str.split(', ')
            imm = int(imm, 0)
        except Exception:
            continue
        if imm != lo:
            continue
        for b in ins[i + 1:i + 6]:
            if b.mnemonic == 'movk' and b.op_str.startswith(reg + ', ') and 'lsl #16' in b.op_str and int(b.op_str.split(', ')[1], 0) == hi:
                print('  code %08x  %s %s ; %s %s' % (a.address, a.mnemonic, a.op_str, b.mnemonic, b.op_str))

pat = struct.pack('<I', want)
idx = 0
while True:
    idx = d.find(pat, idx)
    if idx < 0:
        break
    va, sn = off2va(idx)
    if va:
        print('  data %08x off %07x %s' % (va, idx, sn))
    idx += 4
