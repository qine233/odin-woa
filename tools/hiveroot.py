#!/usr/bin/env python3
"""Print the root key name of one or more hives (what Windows uses to name it).

usage: hiveroot.py <hive> [...]
"""
import ctypes, sys

lib = ctypes.CDLL("/opt/homebrew/opt/hivex/lib/libhivex.0.dylib")
lib.hivex_open.restype = ctypes.c_void_p
lib.hivex_open.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.c_int, ctypes.c_int]
lib.hivex_root.restype = ctypes.c_size_t
lib.hivex_root.argtypes = [ctypes.c_void_p]
lib.hivex_node_name.restype = ctypes.c_char_p
lib.hivex_node_name.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
lib.hivex_close.argtypes = [ctypes.c_void_p]

for p in sys.argv[1:]:
    h = lib.hivex_open(p.encode(), 0, 0, 0)
    if not h:
        print(f"{p}: cannot open")
        continue
    root = lib.hivex_root(h)
    nm = (lib.hivex_node_name(h, root) or b'')
    print(f"{p}: root={nm.decode('utf-8', 'replace')!r}")
    lib.hivex_close(h)
