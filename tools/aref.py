#!/usr/bin/env python3
"""Scan an ARM64 PE driver for code that materialises a string address, then
disassemble the containing function.

usage:
  aref.py <file> --find "<substring>" [--len 0x300]
  aref.py <file> --at 0x<RVA> [--len 0x300]

AArch64 .pdata entry: u32 BeginAddress, u32 UnwindData where
  bits 1:0 flag, bits 12:2 FunctionLength in 4-byte units, rest RegF/RegI/H/CR/FrameSize.
"""
import sys, struct
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM
from capstone.arm64 import (ARM64_INS_ADRP, ARM64_INS_ADD, ARM64_INS_BL,
                            ARM64_OP_REG, ARM64_OP_IMM)

path = sys.argv[1]
mode = None
needle = None
at = None
ln = 0x200
i = 2
while i < len(sys.argv):
    a = sys.argv[i]
    if a == '--find':
        mode = 'find'; i += 1; needle = sys.argv[i]
    elif a == '--at':
        mode = 'at'; i += 1; at = int(sys.argv[i], 0)
    elif a == '--len':
        i += 1; ln = int(sys.argv[i], 0)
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


pdr = next(s for s in secs if s[0] == '.pdata')
_, pva, pvsz, proff, prsz = pdr
funcs = []
for k in range(prsz // 8):
    b, u = struct.unpack_from('<II', d, proff + 8 * k)
    if b == 0 or (u & 3):
        continue
    funcs.append((b, b + ((u >> 2) & 0x7FF) * 4))
funcs.sort()
print('functions: %d  first %X last %X' % (len(funcs), funcs[0][0], funcs[-1][1]))


def fn_of(rva):
    for b, e in funcs:
        if b <= rva < e:
            return b, e
    return None


md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
md.detail = True

if mode == 'find':
    targets = []
    for enc in ('utf-16-le', 'latin-1'):
        try:
            nb = needle.encode(enc)
        except Exception:
            continue
        p = 0
        while True:
            p = d.find(nb, p)
            if p < 0:
                break
            r = off2rva(p)
            if r and r not in targets:
                targets.append(r)
            p += 1
    print('string RVAs:', ['%X' % t for t in targets])
    refs = []
    for b, e in funcs:
        o, o2 = rva2off(b), rva2off(e)
        if o is None or o2 is None:
            continue
        regs = {}
        for ins in md.disasm(d[o:o2], b):
            if ins.id == ARM64_INS_ADRP:
                op = ins.operands
                if len(op) == 2 and op[0].type == ARM64_OP_REG and op[1].type == ARM64_OP_IMM:
                    regs[ins.reg_name(op[0].reg)] = op[1].imm
            elif ins.id == ARM64_INS_ADD:
                op = ins.operands
                if len(op) == 3 and op[1].type == ARM64_OP_REG and op[2].type == ARM64_OP_IMM:
                    r = ins.reg_name(op[1].reg)
                    if r in regs and (regs[r] + op[2].imm) in targets:
                        refs.append((ins.address, b, e))
    print('refs:', ['%X in %X-%X' % r for r in refs])
    for a, b, e in refs:
        print('\n########## func %X-%X  (ref @%X)' % (b, e, a))
        o = rva2off(b)
        for ins in md.disasm(d[o:o + ln], b):
            mark = '>>' if ins.address == a else '  '
            print('%s %08X  %-7s %s' % (mark, ins.address, ins.mnemonic, ins.op_str))

elif mode == 'at':
    fr = fn_of(at)
    print('rva %X in func %s' % (at, ('%X-%X' % fr) if fr else '?'))
    start, end = fr if fr else (at, at + ln)
    o = rva2off(start)
    for ins in md.disasm(d[o:o + min(end - start, ln)], start):
        mark = '>>' if ins.address == at else '  '
        print('%s %08X  %-7s %s' % (mark, ins.address, ins.mnemonic, ins.op_str))
