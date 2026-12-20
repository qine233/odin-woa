#!/usr/bin/env python3
"""Recursively walk a hive and print key/value counts + a few invariants.

Used to tell a structurally sound hive from one that an offline editor broke.
usage: hivewalk.py <hive> [--keys]
"""
import ctypes
import sys

LIB = "/opt/homebrew/opt/hivex/lib/libhivex.0.dylib"
lib = ctypes.CDLL(LIB)
lib.hivex_open.restype = ctypes.c_void_p
lib.hivex_open.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.c_int, ctypes.c_int]
lib.hivex_root.restype = ctypes.c_size_t
lib.hivex_root.argtypes = [ctypes.c_void_p]
lib.hivex_node_name.restype = ctypes.c_char_p
lib.hivex_node_name.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
lib.hivex_node_children.restype = ctypes.POINTER(ctypes.c_size_t)
lib.hivex_node_children.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
lib.hivex_node_values.restype = ctypes.POINTER(ctypes.c_size_t)
lib.hivex_node_values.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
lib.hivex_close.argtypes = [ctypes.c_void_p]


def main():
    path = sys.argv[1]
    show = "--keys" in sys.argv
    h = lib.hivex_open(path.encode(), 0, 0, 0)
    if not h:
        print("cannot open", path)
        return 1
    root = lib.hivex_root(h)
    keys = 0
    vals = 0
    maxdepth = 0
    stack = [(root, 0, "")]
    while stack:
        node, depth, path_ = stack.pop()
        keys += 1
        maxdepth = max(maxdepth, depth)
        nv = lib.hivex_node_values(h, node)
        i = 0
        while nv[i]:
            vals += 1
            i += 1
        if show and depth <= 1:
            print("  " * depth + (path_ or "/"))
        nc = lib.hivex_node_children(h, node)
        i = 0
        while nc[i]:
            ch = nc[i]
            nm = lib.hivex_node_name(h, ch)
            stack.append((ch, depth + 1, (path_ + "\\" if path_ else "") + (nm or b"?").decode("latin-1")))
            i += 1
    print(f"{path}: keys={keys} values={vals} maxdepth={maxdepth}")
    lib.hivex_close(h)
    return 0


if __name__ == "__main__":
    sys.exit(main())
