#!/usr/bin/env python3
"""Make a hive 'clean' the minimal way: set Sequence2 = Sequence1 in the base
block and recompute the base-block checksum.  The hive body is left untouched,
so nothing is lost -- only the pending .LOG transactions are given up, exactly
like a machine that lost power.  Use after a hard reset leaves the hive DIRTY.

usage: hiveseq.py <hive> [...]
"""
import struct, sys

def load(p):
    with open(p, 'rb') as f:
        return bytearray(f.read())

def fix(p):
    d = load(p)
    if d[:4] != b'regf':
        print(f"{p}: not a hive ({d[:4]!r})"); return False
    s1, s2 = struct.unpack_from('<II', d, 4)
    if s1 == s2:
        print(f"{p}: already clean ({s1:#010x})"); return True
    struct.pack_into('<I', d, 8, s1)
    x = 0
    for i in range(0, 0x1FC, 4):
        x ^= struct.unpack_from('<I', d, i)[0]
    x = 0xFFFFFFFF if x in (0, 0xFFFFFFFF) else x
    struct.pack_into('<I', d, 0x1FC, x)
    with open(p, 'wb') as f:
        f.write(d)
    a, b = struct.unpack_from('<II', d, 4)
    print(f"{p}: seq {s1:#010x}/{s2:#010x} -> {a:#010x}/{b:#010x}  checksum {x:#010x}")
    return True

for path in sys.argv[1:]:
    fix(path)
