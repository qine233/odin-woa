#!/usr/bin/env python3
"""Dump UNICODE_STRING structs / strings at VAs."""
import sys, struct
P = 'out/odin-gpu-pkg/qcdxkm8350.sys'
d = open(P, 'rb').read()
secs = [('DxKmdAto', 0x1000, 0xcc, 0x400, 0x200), ('.text', 0x2000, 0x169c30, 0x600, 0x169e00),
        ('.rdata', 0x16c000, 0x802d4, 0x16a400, 0x80400), ('.data', 0x1ed000, 0xeb1a8, 0x1ea800, 0x26a00),
        ('.pdata', 0x2d9000, 0x6908, 0x211200, 0x6a00), ('PAGE', 0x2e0000, 0xf709c, 0x217c00, 0xf7200),
        ('PAGEDATA', 0x3d8000, 0xcec, 0x30ee00, 0xe00), ('INIT', 0x3d9000, 0x151c, 0x30fc00, 0x1600)]
def va2off(va):
    for n, sva, vsz, roff, rsz in secs:
        if sva <= va < sva + max(vsz, rsz):
            o = roff + (va - sva)
            if o < len(d):
                return o
    return None
def ustr(va):
    o = va2off(va)
    if o is None: return None
    ln = struct.unpack_from('<H', d, o)[0]
    buf = struct.unpack_from('<Q', d, o + 8)[0]
    if buf >= 0x140000000: buf -= 0x140000000
    bo = va2off(buf)
    if bo is None: return None
    return d[bo:bo + ln].decode('utf-16le', 'replace')
if __name__ == '__main__':
    for a in sys.argv[1:]:
        va = int(a, 16)
        print(hex(va), repr(ustr(va)))
