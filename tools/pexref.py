#!/usr/bin/env python3
"""generic adrp/add|ldr + pc-relative-literal xref finder for aarch64 PE.

usage: pexref.py <file> <target_hex> [target_hex ...]
"""
import sys, struct
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM
from capstone.arm64 import ARM64_OP_REG, ARM64_OP_IMM, ARM64_OP_MEM

path = sys.argv[1]
targets = {int(x, 16) for x in sys.argv[2:]}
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

md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
md.detail = True
md.skipdata = True
for n, sva, vsz, roff, rsz in secs:
    if not (n.startswith('.text') or n in ('PAGE', 'INIT')):
        continue
    code = d[roff:roff + min(vsz, rsz)]
    regs = {}
    for ins in md.disasm(code, sva):
        if ins.id == 0:
            continue
        m, ops = ins.mnemonic, ins.operands
        if m == 'adrp' and len(ops) == 2:
            regs[ops[0].reg] = ops[1].imm
            continue
        hit = None
        if m in ('add', 'ldr') and len(ops) >= 2:
            if len(ops) == 2 and ops[1].type == ARM64_OP_IMM and ops[1].imm in targets:
                hit = ops[1].imm
            elif len(ops) >= 3 and ops[1].type == ARM64_OP_REG and ops[1].reg in regs:
                b = ops[1].reg
                if ops[2].type == ARM64_OP_IMM:
                    a = regs[b] + ops[2].imm
                elif ops[2].type == ARM64_OP_MEM and ops[2].mem.base == b:
                    a = regs[b] + ops[2].mem.disp
                else:
                    a = None
                if a in targets:
                    hit = a
                if m == 'add' and ops[0].reg == b and a is not None:
                    regs[b] = a
        if hit is not None:
            print('%08x  %-5s %s' % (ins.address, m, ins.op_str))
