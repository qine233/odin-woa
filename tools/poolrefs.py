#!/usr/bin/env python3
"""poolrefs.py - find which instruction/function reads given literal-pool RVAs.

ARM64 literal loads are `ldr wN, [pc, #off]`; capstone reports the absolute
target in mem.disp with base == 0. Enclosing function comes from .pdata
(RUNTIME_FUNCTIONs), which is exact for release images.

  usage: tools/poolrefs.py <pe> <rva> [<rva> ...]
"""
import struct, sys
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM, CS_OP_MEM, CS_OP_IMM

def pe_sections(d):
    e = struct.unpack_from('<I', d, 0x3c)[0]
    coff = e + 4
    nsec = struct.unpack_from('<H', d, coff + 2)[0]
    opthsz = struct.unpack_from('<H', d, coff + 16)[0]
    opt = coff + 20
    out = {}
    s = opt + opthsz
    for i in range(nsec):
        o = s + i * 40
        name = d[o:o+8].rstrip(b'\0').decode(errors='replace')
        vsz, vrva, rsz, rptr = struct.unpack_from('<IIII', d, o + 8)
        out[name] = (vrva, max(vsz, rsz), rptr, rsz)
    return out

def main():
    path = sys.argv[1]
    targets = set(int(x, 16) for x in sys.argv[2:])
    d = open(path, 'rb').read()
    secs = pe_sections(d)

    # parse .pdata -> function ranges
    funcs = []
    if '.pdata' in secs:
        vrva, vsz, rptr, rsz = secs['.pdata']
        for off in range(0, rsz, 12):
            begin, end, unwind = struct.unpack_from('<III', d, rptr + off)
            if begin == 0 and end == 0:
                continue
            funcs.append((begin, end))
    funcs.sort()
    starts = [f[0] for f in funcs]

    def enclosing(rva):
        i = 0
        lo, hi = 0, len(starts) - 1
        while lo <= hi:
            mid = (lo + hi) // 2
            if starts[mid] <= rva:
                i = mid; lo = mid + 1
            else:
                hi = mid - 1
        b, e = funcs[i]
        if b <= rva < e:
            return b, e
        return None

    # scan executable sections for literal loads hitting the targets
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    md.skipdata = True
    md.detail = True
    found = {}
    for name in ('.text', 'PAGE', 'INIT'):
        if name not in secs:
            continue
        vrva, vsz, rptr, rsz = secs[name]
        code = d[rptr:rptr + rsz]
        for ins in md.disasm(code, vrva):
            if ins.mnemonic.startswith('.'):
                continue
            try:
                ops = ins.operands
            except Exception:
                continue
            tgt = None
            if len(ops) == 2:
                if ops[1].type == CS_OP_MEM and ops[1].mem.base == 0:
                    tgt = ops[1].mem.disp
                elif ops[1].type == CS_OP_IMM:
                    tgt = ops[1].imm
            if tgt in targets:
                found.setdefault(tgt, []).append((ins.address, name))

    for t in sorted(targets):
        print(f"target rva 0x{t:x}")
        for addr, sec in found.get(t, []):
            enc = enclosing(addr)
            if enc:
                print(f"   read by 0x{addr:x} ({sec})   in function 0x{enc[0]:x}..0x{enc[1]:x}"
                      f"  (+0x{addr-enc[0]:x})")
            else:
                print(f"   read by 0x{addr:x} ({sec})   (no .pdata entry)")
        if t not in found:
            print("   no literal load found (may be addressed via register)")

if __name__ == '__main__':
    main()
