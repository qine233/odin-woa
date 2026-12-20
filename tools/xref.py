#!/usr/bin/env python3
"""Find adrp/add|ldr references to a target RVA in qcdxkm8350.sys.
usage: xref.py <target_rva_hex>"""
import sys, struct
from capstone import *
from capstone.arm64 import ARM64_OP_REG, ARM64_OP_IMM, ARM64_OP_MEM

P = 'out/odin-gpu-pkg/qcdxkm8350.sys'
d = open(P, 'rb').read()
secs = [('DxKmdAto', 0x1000, 0xcc, 0x400, 0x200), ('.text', 0x2000, 0x169c30, 0x600, 0x169e00),
        ('.rdata', 0x16c000, 0x802d4, 0x16a400, 0x80400), ('.data', 0x1ed000, 0xeb1a8, 0x1ea800, 0x26a00),
        ('.pdata', 0x2d9000, 0x6908, 0x211200, 0x6a00), ('PAGE', 0x2e0000, 0xf709c, 0x217c00, 0xf7200),
        ('PAGEDATA', 0x3d8000, 0xcec, 0x30ee00, 0xe00), ('INIT', 0x3d9000, 0x151c, 0x30fc00, 0x1600),
        ('.rsrc', 0x3db000, 0x4f8, 0x311200, 0x600), ('.reloc', 0x3dc000, 0x1290, 0x311800, 0x1400)]

def in_sec(va, names=('.text', 'PAGE', 'INIT')):
    for n, sva, vsz, roff, rsz in secs:
        if sva <= va < sva + max(vsz, rsz) and n in names:
            return True
    return False

target = int(sys.argv[1], 16)
md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
md.detail = True
md.skipdata = True
for n, sva, vsz, roff, rsz in secs:
    if n not in ('.text', 'PAGE', 'INIT'):
        continue
    code = d[roff:roff + min(vsz, rsz)]
    regs = {}
    for ins in md.disasm(code, sva):
        if ins.id == 0:
            continue
        m = ins.mnemonic
        ops = ins.operands
        if m == 'adrp' and len(ops) == 2:
            regs[ops[0].reg] = ops[1].imm
        elif m in ('add', 'ldr') and len(ops) >= 3 and ops[1].type == ARM64_OP_REG and ops[0].type == ARM64_OP_REG:
            base = ops[1].reg
            if base not in regs:
                continue
            if ops[2].type == ARM64_OP_IMM:
                addr = regs[base] + ops[2].imm
            elif ops[2].type == ARM64_OP_MEM and ops[2].mem.base == base:
                addr = regs[base] + ops[2].mem.disp
            else:
                continue
            if ops[0].reg == base and m == 'add':
                regs[regs and base] = addr
            if addr == target:
                print(hex(ins.address), m, ins.op_str)
