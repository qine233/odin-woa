#!/usr/bin/env python3
"""Rewrite a Windows hive so both base-block sequence numbers match and the
checksum is recomputed -- i.e. turn a hive left DIRTY by a hard reset into one
Windows will load without replaying (possibly truncated) .LOG files.

usage: hivecommit.py <hive> [...]
"""
import ctypes, sys, struct

LIB = "/opt/homebrew/opt/hivex/lib/libhivex.0.dylib"
lib = ctypes.CDLL(LIB)
lib.hivex_open.restype = ctypes.c_void_p
lib.hivex_open.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.c_int, ctypes.c_int]
lib.hivex_commit.restype = ctypes.c_int
lib.hivex_commit.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
lib.hivex_close.restype = ctypes.c_int
lib.hivex_close.argtypes = [ctypes.c_void_p]
HIVEX_OPEN_WRITE = 4

def state(p):
    d = open(p, 'rb').read(0x1000)
    s1, s2 = struct.unpack_from('<II', d, 4)
    stored = struct.unpack_from('<I', d, 0x1FC)[0]
    x = 0
    for i in range(0, 0x1FC, 4):
        x ^= struct.unpack_from('<I', d, i)[0]
    calc = 0xFFFFFFFF if x in (0, 0xFFFFFFFF) else x
    return s1, s2, stored, calc

for p in sys.argv[1:]:
    a, b, st, ca = state(p)
    print(f"{p}: before seq={a:08x}/{b:08x} {'CLEAN' if a == b else 'DIRTY'} ck={st:08x}/{ca:08x} {'OK' if st == ca else 'BAD'}")
    h = lib.hivex_open(p.encode(), HIVEX_OPEN_WRITE, 0, 0)
    if not h:
        print("  !! open failed"); continue
    r = lib.hivex_commit(h, None, 0)
    lib.hivex_close(h)
    a, b, st, ca = state(p)
    print(f"  commit rc={r} -> seq={a:08x}/{b:08x} {'CLEAN' if a == b else 'DIRTY'} ck={st:08x}/{ca:08x} {'OK' if st == ca else 'BAD'}")
