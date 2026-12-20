#!/usr/bin/env python3
"""Audit a hive base block from a partial read (>= 64 KB recommended).

Checks: signature, primary/secondary sequence, base-block XOR checksum,
root-cell offset, root key name (the thing Windows uses to name the hive).

usage: hiveaudit.py <file> [...]
"""
import struct, sys, os

def audit(p):
    d = open(p, 'rb').read()
    name = os.path.basename(p)
    out = [f"{name:<28} {len(d):>8}B"]
    if d[:4] != b'regf':
        out.append(f"NOT-A-HIVE sig={d[:4]!r}")
        print("  ".join(out)); return
    s1, s2 = struct.unpack_from('<II', d, 4)
    ck = struct.unpack_from('<I', d, 0x1FC)[0]
    x = 0
    for i in range(0, 0x1FC, 4):
        x ^= struct.unpack_from('<I', d, i)[0]
    x = 0xFFFFFFFF if x in (0, 0xFFFFFFFF) else x
    hb = struct.unpack_from('<I', d, 0x24)[0]      # root cell offset
    dirty = 'DIRTY' if s1 != s2 else 'clean'
    ckok = 'ckOK' if ck == x else f'CK-BAD({ck:#x}!={x:#x})'
    out.append(f"seq {s1:#x}/{s2:#x} {dirty:<5} {ckok}")
    # root key name
    nm = '?'
    base = 0x1000 + hb
    if base + 0x4C <= len(d):
        cell = base + 4          # skip 4-byte cell size
        sig = d[cell:cell+2]
        nlen = struct.unpack_from("<H", d, cell + 0x40)[0]
        if sig == b'nk' and 0 < nlen < 200 and cell + 0x44 + nlen <= len(d):
            nm = d[cell+0x44:cell+0x44+nlen].decode('utf-16le', 'replace')
        else:
            nm = f"badcell({sig!r},len={nlen})"
    else:
        nm = f"root_ofs={hb:#x} beyond read"
    out.append(f"root={nm!r}")
    print("  ".join(out))

for a in sys.argv[1:]:
    audit(a)
