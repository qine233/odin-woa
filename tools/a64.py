#!/usr/bin/env python3
"""Disassemble qcdxkm8350.sys by VA. usage: dis.py <va_hex> [nbytes] [--raw]"""
import sys, struct
from capstone import *

P = 'out/odin-gpu-pkg/qcdxkm8350.sys'
d = open(P, 'rb').read()
secs = [('DxKmdAto', 0x1000, 0xcc, 0x400, 0x200), ('.text', 0x2000, 0x169c30, 0x600, 0x169e00),
        ('.rdata', 0x16c000, 0x802d4, 0x16a400, 0x80400), ('.data', 0x1ed000, 0xeb1a8, 0x1ea800, 0x26a00),
        ('.pdata', 0x2d9000, 0x6908, 0x211200, 0x6a00), ('PAGE', 0x2e0000, 0xf709c, 0x217c00, 0xf7200),
        ('PAGEDATA', 0x3d8000, 0xcec, 0x30ee00, 0xe00), ('INIT', 0x3d9000, 0x151c, 0x30fc00, 0x1600),
        ('.rsrc', 0x3db000, 0x4f8, 0x311200, 0x600), ('.reloc', 0x3dc000, 0x1290, 0x311800, 0x1400)]

def va2off(va):
    for n, sva, vsz, roff, rsz in secs:
        if sva <= va < sva + max(vsz, rsz):
            o = roff + (va - sva)
            if o < len(d):
                return o
    return None

def off2va(off):
    for n, sva, vsz, roff, rsz in secs:
        if roff <= off < roff + rsz:
            return sva + (off - roff)
    return None

def dis(va, n=0x200):
    o = va2off(va)
    if o is None:
        print('bad va'); return
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    md.detail = False
    md.skipdata = True
    code = d[o:o + n]
    for i in md.disasm(code, va):
        s = i.op_str
        if i.mnemonic in ('adrp',):
            pass
        print('%08x  %-8s %s' % (i.address, i.mnemonic, s))

if __name__ == '__main__':
    va = int(sys.argv[1], 16)
    n = int(sys.argv[2], 16) if len(sys.argv) > 2 else 0x200
    dis(va, n)
