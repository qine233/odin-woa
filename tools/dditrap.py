#!/usr/bin/env python3
"""extract qcdxkm8350's DRIVER_INITIALIZATION_DATA table (built on the stack in
DriverEntry at 0x1373c) and optionally trap a slot range with a distinct code.

usage:
  dditrap.py list                 -> slot index : rva : first insn
  dditrap.py trap <from> <to> <imm16>   (imm16 -> mov w0,#~(imm16<<16))
"""
import sys, struct
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM

SRC = 'out/odin-gpu-pkg/qcdxkm8350.sys'
DST = 'out/odin-gpu-pkg/qcdxkm8350.diag.sys'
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


d = open(SRC, 'rb').read()
md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
code = d[va2off(0x1373c):va2off(0x1373c) + 0x400]
regs = {}
slots = {}
for ins in md.disasm(code, 0x1373c):
    m, ops = ins.mnemonic, ins.op_str
    if m == 'adrp':
        r, imm = ops.split(', #')
        regs[r] = int(imm, 16)
    elif m == 'add' and ops.count(',') == 2:
        r, a, imm = [x.strip() for x in ops.split(',')]
        if a in regs and imm.startswith('#'):
            regs[r] = regs[a] + int(imm[1:], 16)
    elif m == 'str' or m == 'stp':
        # str xN, [sp, #off] / stp xN, xM, [sp, #off]
        if '[sp' not in ops:
            continue
        parts = [x.strip() for x in ops.split(',')]
        offs = ops[ops.index('#0x'):].rstrip(']')
        off = int(offs.split()[0][1:], 16)
        rs = []
        for p in parts:
            if p.startswith('x') and p not in ('x29', 'x30') and not p.startswith('[sp'):
                rs.append(p)
        k = 0
        for r in rs:
            if r in regs:
                slots[off + 8 * k] = regs[r]
            k += 1
    if ins.address > 0x13b20:
        break

items = sorted((o, v) for o, v in slots.items() if o >= 0x50)
if sys.argv[1] == 'list':
    for o, v in items:
        idx = (o - 0x58) // 8 if o >= 0x58 else -1
        first = ''
        try:
            off = va2off(v)
            ins = next(md.disasm(d[off:off + 8], v))
            first = ins.mnemonic + ' ' + ins.op_str
        except Exception:
            pass
        print('slot %3d  off %#06x  rva %08x  %s' % (idx, o, v, first))
    sys.exit()

# trap mode
lo, hi, imm16 = int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4], 0)
img = bytearray(open(DST, 'rb').read())


def movn(rd, imm, hw=1):
    return 0x12800000 | (hw << 21) | (imm << 5) | rd


n = 0
for o, v in items:
    idx = (o - 0x58) // 8 if o >= 0x58 else -1
    if idx < lo or idx > hi or idx < 0:
        continue
    off = va2off(v)
    if struct.unpack_from('<I', img, off)[0] != 0xD503237F:   # pacibsp only
        print('skip slot %3d rva %08x (not a function prologue)' % (idx, v))
        continue
    struct.pack_into('<II', img, off, movn(0, imm16), 0xD65F03C0)
    print('trap slot %3d rva %08x -> mov w0,#-%#x ; ret' % (idx, v, (imm16 << 16) | 0xffff))
    n += 1
open(DST, 'wb').write(bytes(img))
print('trapped %d slots, wrote %s' % (n, DST))
