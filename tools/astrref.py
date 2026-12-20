#!/usr/bin/env python3
"""Find AArch64 code that references a literal string inside a PE, and show the
function it lives in.

usage: astrref.py <file> "<substring>" [--ctx 0x80]
       astrref.py <file> --rva 0x1234 [--ctx 0x80]

Prints, for every ADRP(+ADD/LDR) that materialises the string address, the
containing function range from .pdata, the call sites in the neighbourhood and
a disassembly window around the reference.
"""
import sys, struct
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM
from capstone.arm64 import ARM64_OP_IMM, ARM64_OP_REG, ARM64_INS_ADRP, ARM64_INS_ADD, ARM64_INS_BL, ARM64_INS_B

path = sys.argv[1]
needle = None
ctx = 0x60
want_rva = None
i = 2
while i < len(sys.argv):
    a = sys.argv[i]
    if a == '--ctx':
        i += 1
        ctx = int(sys.argv[i], 0)
    elif a == '--rva':
        i += 1
        want_rva = int(sys.argv[i], 0)
    else:
        needle = a
    i += 1

d = open(path, 'rb').read()
pe = struct.unpack_from('<I', d, 0x3c)[0]
nsec = struct.unpack_from('<H', d, pe + 6)[0]
optsz = struct.unpack_from('<H', d, pe + 20)[0]
base = pe + 24 + optsz
secs = []
for k in range(nsec):
    o = base + 40 * k
    name = d[o:o + 8].rstrip(b'\0').decode('latin1')
    vsz, va, rsz, roff = struct.unpack_from('<IIII', d, o + 8)
    secs.append((name, va, vsz, roff, rsz))


def rva2off(va):
    for n, sva, vsz, roff, rsz in secs:
        if sva <= va < sva + max(vsz, rsz) and roff:
            return roff + (va - sva)
    return None


def off2rva(off):
    for n, sva, vsz, roff, rsz in secs:
        if roff <= off < roff + rsz:
            return sva + (off - roff)
    return None


# --- locate the string ----------------------------------------------------
if want_rva is None:
    nb = needle.encode('utf-16-le')
    hits = []
    p = 0
    while True:
        p = d.find(nb, p)
        if p < 0:
            break
        hits.append(p)
        p += 2
    print('utf16 hits for %r: %s' % (needle, ['%X' % h for h in hits]))
    nb8 = needle.encode()
    p = 0
    while True:
        p = d.find(nb8, p)
        if p < 0:
            break
        hits.append(p)
        p += 1
    hits = sorted(set(hits))
    if not hits:
        sys.exit('string not found')
    targets = [off2rva(h) for h in hits if off2rva(h)]
else:
    targets = [want_rva]
print('target RVAs:', ['%X' % t for t in targets])


# --- .pdata function ranges ----------------------------------------------
ranges = []
pdr = next((s for s in secs if s[0] == '.pdata'), None)
if pdr:
    n, sva, vsz, roff, rsz = pdr
    cnt = rsz // 8
    for k in range(cnt):
        begin, unwind = struct.unpack_from('<II', d, roff + 8 * k)
        if begin == 0:
            continue
        if unwind & 0x3:
            continue                 # packed/unwind-data form, no length
        ranges.append((begin, begin + (unwind >> 2) * 4))
ranges.sort()


def fn_of(rva):
    best = None
    for b, e in ranges:
        if b <= rva < e:
            best = (b, e)
            break
    return best


# --- disassemble .text, tracking adrp ------------------------------------
txt = next((s for s in secs if s[0] == '.text'), None)
if not txt:
    sys.exit('no .text')
_, tva, tvsz, troff, trsz = txt
code = d[troff:troff + trsz]
md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
md.detail = True

pages = {}
regs = {}
hits = []
for ins in md.disasm(code, tva):
    if ins.id == ARM64_INS_ADRP:
        op = ins.operands
        if len(op) == 2 and op[0].type == ARM64_OP_REG and op[1].type == ARM64_OP_IMM:
            regs[ins.reg_name(op[0].reg)] = op[1].imm
        continue
    if ins.id == ARM64_INS_ADD:
        op = ins.operands
        if len(op) == 3 and op[1].type == ARM64_OP_REG and op[2].type == ARM64_OP_IMM:
            r = ins.reg_name(op[1].reg)
            if r in regs:
                addr = regs[r] + op[2].imm
                if addr in targets:
                    hits.append((ins.address, 'add', r, addr))
    if ins.id == ARM64_INS_BL or ins.id == ARM64_INS_B:
        continue

print('references:', ['%X' % h[0] for h in hits])
for addr, kind, r, t in hits:
    fr = fn_of(addr)
    print('\n=== ref @%X  target %X  func %s' % (addr, t, ('%X-%X' % fr) if fr else '?'))
    lo = max((fr[0] if fr else addr - ctx), addr - ctx)
    hi = addr + ctx
    off = rva2off(lo)
    if off is None:
        continue
    win = d[off:off + (hi - lo)]
    for ins in md.disasm(win, lo):
        mark = '>>' if ins.address == addr else '  '
        print('%s %08X  %-8s %s' % (mark, ins.address, ins.mnemonic, ins.op_str))
