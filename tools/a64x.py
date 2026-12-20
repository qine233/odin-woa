#!/usr/bin/env python3
"""Annotated disasm: resolves adrp/add inline UTF-16 strings. usage: a64x.py <va> <nbytes>"""
import sys, struct, re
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
            if o < len(d): return o
    return None
def secname(va):
    for n, sva, vsz, roff, rsz in secs:
        if sva <= va < sva + max(vsz, rsz): return n
    return '?'
def try_str(va):
    o = va2off(va)
    if o is None: return None
    out = []
    for i in range(0, 96, 2):
        if o + i + 1 >= len(d): break
        c = d[o+i] | (d[o+i+1] << 8)
        if c == 0:
            if len(out) >= 3 and all(0x20 <= ord(x) < 0x7f for x in out):
                return ''.join(out)
            return None
        out.append(chr(c))
        if not (0x20 <= c < 0x7f): return None
    return None
iat = {}
try:
    import importlib.util
    spec = importlib.util.spec_from_file_location('imp', 'tools/imp.py')
except Exception:
    pass
# cheap iat names table
IATNAMES = {}

def load_iat():
    pe = struct.unpack_from('<I', d, 0x3c)[0]
    nsec = struct.unpack_from('<H', d, pe + 6)[0]
    opt = pe + 24
    dd = opt + 112
    imp_rva = struct.unpack_from('<I', d, dd + 8)[0]
    so = opt + struct.unpack_from('<H', d, pe + 20)[0]
    def r2o(rva):
        for i in range(nsec):
            o = so + i * 40
            vsz, va, rsz, roff = struct.unpack_from('<IIII', d, o + 8)
            if va <= rva < va + max(vsz, rsz): return roff + (rva - va)
        return None
    def cstr(o):
        e = d.index(b'\0', o); return d[o:e].decode('latin1')
    o = r2o(imp_rva)
    while True:
        ilt, ts, fc, nameRva, first = struct.unpack_from('<IIIII', d, o)
        if nameRva == 0: break
        dll = cstr(r2o(nameRva))
        t = r2o(ilt or first); idx = 0
        while True:
            v = struct.unpack_from('<Q', d, t + idx * 8)[0]
            if v == 0: break
            if v >> 63: nm = 'ord#%d' % (v & 0xffff)
            else: nm = cstr(r2o(v) + 2)
            IATNAMES[first + idx * 8] = dll + '!' + nm
            idx += 1
        o += 20
load_iat()

md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
md.skipdata = True
va = int(sys.argv[1], 16); n = int(sys.argv[2], 16)
o = va2off(va)
regs = {}
for i in md.disasm(d[o:o+n], va):
    cm = ''
    mn, ops = i.mnemonic, i.op_str
    m = re.match(r'^(x\d+|w\d+), #(0x[0-9a-f]+)$', ops)
    if mn == 'adrp' and m:
        regs[m.group(1)] = int(m.group(2), 16)
    elif mn == 'add' and regs:
        m2 = re.match(r'^(x\d+), (x\d+|w\d+), #(0x[0-9a-f]+)$', ops)
        if m2 and m2.group(2) in regs:
            t = regs[m2.group(2)] + int(m2.group(3), 16)
            regs[m2.group(1)] = t
            s = try_str(t)
            if s: cm = ' ; "%s"' % s
            else: cm = ' ; %s' % secname(t)
    elif mn == 'ldr' and '#' in ops:
        m2 = re.match(r'^(x\d+), \[(x\d+), #(0x[0-9a-f]+)\]$', ops)
        if m2 and m2.group(2) in regs:
            t = regs[m2.group(2)] + int(m2.group(3), 16)
            cm = ' ; %s' % IATNAMES.get(t, secname(t))
    elif mn == 'bl':
        m2 = re.match(r'^#(0x[0-9a-f]+)$', ops)
        if m2:
            t = int(m2.group(1), 16)
            if t in IATNAMES: cm = ' ; ' + IATNAMES[t]
    print('%08x  %-8s %-28s%s' % (i.address, mn, ops, cm))
