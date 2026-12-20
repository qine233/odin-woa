#!/usr/bin/env python3
"""findstatus2.py - locate where an ARM64 PE materialises specific 32-bit values.

Scans EVERY executable section (.text, PAGE, fothk, INIT ...).  This matters for
dxgkrnl: its .text is only 0xa0400 but most of the driver lives in the 3 MB
PAGE section, so a .text-only scan misses almost every site.

Two encodings are covered:
  * movz/movk chains with arbitrary shifts   (movz wN,#0x17 / movk wN,#0xc000,lsl#16)
  * PC-relative literal loads                (ldr wN,[pc,#imm] -> pool word)

  usage: tools/findstatus2.py <pe> <hexvalue> [<hexvalue> ...]
"""
import struct, sys
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM, CS_OP_IMM, CS_OP_REG, CS_OP_MEM


def sections(d):
    e = struct.unpack_from('<I', d, 0x3c)[0]
    nsec = struct.unpack_from('<H', d, e + 6)[0]
    optsz = struct.unpack_from('<H', d, e + 20)[0]
    s = e + 24 + optsz
    out = []
    for i in range(nsec):
        o = s + i * 40
        name = d[o:o + 8].rstrip(b'\0').decode(errors='replace')
        vsz, vrva, rsz, rptr = struct.unpack_from('<IIII', d, o + 8)
        ch = struct.unpack_from('<I', d, o + 36)[0]
        out.append((name, vrva, max(vsz, rsz), rptr, rsz, ch))
    return out


def rva_to_off(secs, rva):
    for name, vrva, vsz, rptr, rsz, ch in secs:
        if vrva <= rva < vrva + vsz and rsz:
            return rptr + (rva - vrva)
    return None


def main():
    path = sys.argv[1]
    wants = set(int(x, 16) for x in sys.argv[2:])
    d = open(path, 'rb').read()
    secs = sections(d)

    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    md.detail = True
    md.skipdata = True

    total_insn = 0
    hits = []
    for (name, vrva, vsz, rptr, rsz, ch) in secs:
        if not (ch & 0x20000000) or rsz == 0:
            continue
        code = d[rptr:rptr + rsz]
        fields = {}
        n = 0
        sh = 0
        for ins in md.disasm(code, vrva):
            n += 1
            m = ins.mnemonic
            if m.startswith('.'):
                continue
            try:
                ops = ins.operands
            except Exception:
                continue

            if m in ('movz', 'movk') and len(ops) >= 2 and ops[0].type == CS_OP_REG and ops[1].type == CS_OP_IMM:
                reg = ops[0].reg
                imm = ops[1].imm
                shift = 0
                for extra in ops[2:]:
                    if extra.type == CS_OP_IMM:
                        shift = extra.imm
                idx = shift // 16
                if not (0 <= idx < 4):
                    continue
                if m == 'movz':
                    fields[reg] = [None, None, None, None]
                f = fields.setdefault(reg, [None, None, None, None])
                f[idx] = imm & 0xffff
                val = 0
                for i, x in enumerate(f):
                    if x:
                        val |= x << (16 * i)
                if val in wants and m == 'movk':
                    hits.append((name, ins.address, 'movz/movk', val, None))
                continue

            if m in ('ldr', 'ldrsw') and len(ops) == 2 and ops[0].type == CS_OP_REG and ops[1].type == CS_OP_MEM:
                mem = ops[1].mem
                if mem.base == 0:
                    target = mem.disp
                    off = rva_to_off(secs, target)
                    if off is not None and off + 4 <= len(d):
                        val = struct.unpack_from('<I', d, off)[0]
                        if val in wants:
                            hits.append((name, ins.address, 'ldr-pool', val, target))
                continue

            if ops and ops[0].type == CS_OP_REG:
                fields.pop(ops[0].reg, None)
        total_insn += n
        print(f"{name:9s} rva=0x{vrva:07x} size=0x{rsz:07x} insn={n}")

    print(f"instructions scanned: {total_insn}")
    print(f"hits: {len(hits)}")
    for name, addr, kind, val, tgt in hits:
        extra = f"  pool@0x{tgt:x}" if tgt else ""
        print(f"  {name}  rva=0x{addr:x}  {kind}  value=0x{val:08x}{extra}")


if __name__ == '__main__':
    main()
