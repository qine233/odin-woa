#!/usr/bin/env python3
"""findstatus.py - locate where an ARM64 PE materialises specific 32-bit values.

Two encodings are covered:
  * movz/movk chains with arbitrary shifts  (movz wN,#0xC000,lsl#16 / movk wN,#0x182)
  * PC-relative literal loads               (ldr wN, [pc, #imm])  -> pool word

  usage: tools/findstatus.py <pe> <hexstatus> [<hexstatus> ...]
"""
import struct, sys
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM, CS_OP_IMM, CS_OP_REG, CS_OP_MEM

def pe_sections(d):
    e = struct.unpack_from('<I', d, 0x3c)[0]
    coff = e + 4
    nsec = struct.unpack_from('<H', d, coff + 2)[0]
    opthsz = struct.unpack_from('<H', d, coff + 16)[0]
    opt = coff + 20
    out = []
    s = opt + opthsz
    for i in range(nsec):
        o = s + i * 40
        name = d[o:o+8].rstrip(b'\0').decode(errors='replace')
        vsz, vrva, rsz, rptr = struct.unpack_from('<IIII', d, o + 8)
        ch = struct.unpack_from('<I', d, o + 36)[0]
        out.append((name, vrva, max(vsz, rsz), rptr, rsz, ch))
    return out

def rva_to_off(secs, rva):
    for name, vrva, vsz, rptr, rsz, ch in secs:
        if vrva <= rva < vrva + vsz:
            return rptr + (rva - vrva)
    return None

def main():
    path = sys.argv[1]
    wants = set(int(x, 16) for x in sys.argv[2:])
    d = open(path, 'rb').read()
    secs = pe_sections(d)
    code_secs = [s for s in secs if s[5] & 0x20000000 and s[4] > 0]
    total = 0
    all_hits = []
    for (name, vrva, vsz, rptr, rsz, ch) in code_secs:
        r = scan_section(d[rptr:rptr + rsz], vrva, wants)
        print(f"{name} rva=0x{vrva:x} size=0x{rsz:x} hits={len(r)}")
        total += r[1] if isinstance(r, tuple) else 0
        all_hits.extend(r[0] if isinstance(r, tuple) else r)
    print('TOTAL_HITS', len(all_hits))
    for h in all_hits:
        print(h)


def scan_section(code, vrva, wants):
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    md.detail = True
    md.skipdata = True

    fields = {}
    hits = []
    insn = 0
    for ins in md.disasm(code, vrva):
        insn += 1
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
            sh = 0
            for extra in ops[2:]:
                try:
                    if extra.type == CS_OP_IMM:
                        sh = extra.imm
                except Exception:
                    pass
            idx = sh // 16
            if not (0 <= idx < 4):
                continue
            if m == 'movz':
                fields[reg] = [None, None, None, None]
            f = fields.setdefault(reg, [None, None, None, None])
            f[idx] = imm & 0xffff
            val = 0
            for i, x in enumerate(f):
                if x:
                    val |= (x & 0xffff) << (16 * i)
            if val in wants:
                hits.append(('movzk', ins.address, val, None))
            continue

        if m in ('ldr', 'ldrsw') and len(ops) == 2 and ops[0].type == CS_OP_REG and ops[1].type == CS_OP_MEM:
            mem = ops[1].mem
            if mem.base == 0:
                target = mem.disp
                off = rva_to_off(secs, target)
                if off is not None and off + 4 <= len(d):
                    val = struct.unpack_from('<I', d, off)[0]
                    if val in wants:
                        hits.append(('ldr', ins.address, val, target))
                continue

        if ops and ops[0].type == CS_OP_REG:
            fields.pop(ops[0].reg, None)

    print(f"instructions scanned: {insn}")
    for kind, addr, val, tgt in hits:
        extra = f"  pool@0x{tgt:x}" if tgt else ""
        print(f"  rva=0x{addr:x}  {kind}  value=0x{val:08x}{extra}")

if __name__ == '__main__':
    main()
