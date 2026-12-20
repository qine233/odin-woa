#!/usr/bin/env python3
"""Delete a value from an offline registry hive via libhivex.

Usage: hivedel.py <hive> <key-path> <value-name>

Needed because tools/hiveset's `del` writes a zero-length REG_NONE instead of
removing the value, which leaves `lsval` showing `hex(0):` -- fine for most
values but not for ProfileList\\<SID>\\State, where Windows wants "absent".
"""
import ctypes
import sys

LIB = "/opt/homebrew/opt/hivex/lib/libhivex.0.dylib"
HIVEX_OPEN_WRITE = 4

h = ctypes.CDLL(LIB)
h.hivex_open.restype = ctypes.c_void_p
h.hivex_open.argtypes = [ctypes.c_char_p, ctypes.c_int]
h.hivex_root.restype = ctypes.c_size_t
h.hivex_root.argtypes = [ctypes.c_void_p]
h.hivex_node_get_child.restype = ctypes.c_size_t
h.hivex_node_get_child.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_char_p]
h.hivex_node_delete_value.restype = ctypes.c_int
h.hivex_node_delete_value.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_char_p]
h.hivex_commit.restype = ctypes.c_int
h.hivex_commit.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
h.hivex_close.restype = ctypes.c_int
h.hivex_close.argtypes = [ctypes.c_void_p]


def main():
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    path, keypath, name = sys.argv[1], sys.argv[2], sys.argv[3]

    hive = h.hivex_open(path.encode(), HIVEX_OPEN_WRITE)
    if not hive:
        sys.exit("cannot open hive (write)")
    node = h.hivex_root(hive)
    for part in [p for p in keypath.split("\\") if p]:
        nxt = h.hivex_node_get_child(hive, node, part.encode())
        if not nxt:
            sys.exit("subkey not found: %s" % part)
        node = nxt

    rc = h.hivex_node_delete_value(hive, node, name.encode())
    if h.hivex_commit(hive, None, 0) != 0:
        sys.exit("commit failed")
    h.hivex_close(hive)
    print("ok: deleted %s\\%s (rc=%d)" % (keypath, name, rc))


if __name__ == "__main__":
    main()
