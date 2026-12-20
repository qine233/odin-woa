#!/usr/bin/env python3
"""find where a 32-bit NTSTATUS constant is materialised in qcdxkm8350.sys

usage: statcode.py 0xC0000182
reports: movz+movk pairs, and .rdata/.data literals + their ldr xrefs
"""
import sys, struct
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM

P = 'out/odin-gpu-pkg/qcdxkm8350.sys'
d = open(P, 'rb').read()
SECS = [('DxKmdAto', 0x1000, 0xcc, 0x400, 0x200), ('.text', 0x2000, 0x169c30, 0x600, 0x169e00),
        ('.rdata', 0x16c000, 0x802d4, 0x16a400, 0x80400), ('.data', 0x1ed000, 0xeb1a8, 0x1ea800, 0x26a00),
        ('.pdata', 0x2d9000, 0x6908, 0x211200, 0x6a00), ('PAGE', 0x2e0000, 0xf709c, 0x217c00, 0xf7200),
        ('PAGEDATA', 0x3d8000, 0xcec, 0x30ee00, 0xe00), ('INIT', 0x3d9000, 0x151c, 0x30fc00, 0x1600),
        ('.rsrc', 0x3db000, 0x4f8, 0x311200, 0x600), ('.reloc', 0x3dc000, 0x1290, 0x311800, 0x1400)]

def va2off(rva):
    for n, sva, vsz, roff, rsz in SECS:
        if sva <= rva < sva + max(vsz, rsz):
            return roff + (rva - sva)
    raise SystemExit('bad rva %x' % rva)

def off2va(off):
    for n, sva, vsz, roff, rsz in SECS:
        if roff <= off < roff + rsz:
            return sva + (off - roff)
    return None

want = int(sys.argv[1], 0)
lo = want & 0xffff
hi = (want >> 16) & 0xffff
md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)

print('const %08x  lo=%04x hi=%04x' % (want, lo, hi))
# 1) materialisation: mov/movz lo then movk hi within next 6 insns, same reg
for name, sva, vsz, roff, rsz in SECS:
    if name not in ('.text', 'PAGE', 'INIT'):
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
            if b.mnemonic == 'movk' and b.op_str.startswith(reg + ', ') and 'lsl #16' in b.op_str:
                if int(b.op_str.split(', ')[1], 0) == hi:
                    print('  code %08x  %s ; %s' % (a.address, a.mnemonic + ' ' + a.op_str, b.mnemonic + ' ' + b.op_str))

# 2) literals
pat = struct.pack('<I', want)
idx = 0
while True:
    idx = d.find(pat, idx)
    if idx < 0:
        break
    va = off2va(idx)
    if va:
        print('  data %08x (off %x) in %s' % (va, idx, next((n for n, s, v, r, z in SECS if r <= idx < r + z), '?')))
    idx += 4
