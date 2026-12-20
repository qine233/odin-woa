#!/usr/bin/env python3
"""Set individual values in an offline Windows registry hive via libhivex.

Unlike hiveset.py (which rewrites every value at a node via hivexsh and can
choke on hex(3) values), this sets only the named value and leaves all other
values untouched.

Usage:
  hivesetval.py <hive> <key-path> <value-name> <str|dword|multi> <value> [<value> ...]
"""
import ctypes
import struct
import sys

LIB = "/opt/homebrew/opt/hivex/lib/libhivex.0.dylib"
HIVEX_OPEN_WRITE = 4


class HiveSetValue(ctypes.Structure):
    _fields_ = [("key", ctypes.c_char_p),
                ("t", ctypes.c_int),
                ("len", ctypes.c_size_t),
                ("value", ctypes.c_void_p)]


h = ctypes.CDLL(LIB)
h.hivex_open.restype = ctypes.c_void_p
h.hivex_open.argtypes = [ctypes.c_char_p, ctypes.c_int]
h.hivex_root.restype = ctypes.c_size_t
h.hivex_root.argtypes = [ctypes.c_void_p]
h.hivex_node_get_child.restype = ctypes.c_size_t
h.hivex_node_get_child.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_char_p]
h.hivex_node_set_value.restype = ctypes.c_int
h.hivex_node_set_value.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                   ctypes.POINTER(HiveSetValue), ctypes.c_int]
h.hivex_commit.restype = ctypes.c_int
h.hivex_commit.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
h.hivex_close.restype = ctypes.c_int
h.hivex_close.argtypes = [ctypes.c_void_p]


def main():
    if len(sys.argv) < 6:
        sys.exit(__doc__)
    path, keypath, name, kind = sys.argv[1:5]
    vals = sys.argv[5:]
    if kind == "str":
        blob = (vals[0] + "\0").encode("utf-16-le")
        regtype = 1
    elif kind == "dword":
        blob = struct.pack("<I", int(vals[0], 0) & 0xFFFFFFFF)
        regtype = 4
    elif kind == "multi":
        blob = b"".join(s.encode("utf-16-le") + b"\x00\x00" for s in vals) + b"\x00\x00"
        regtype = 7
    else:
        sys.exit("unknown kind: %s" % kind)

    hive = h.hivex_open(path.encode(), HIVEX_OPEN_WRITE)
    if not hive:
        sys.exit("cannot open hive (write)")
    node = h.hivex_root(hive)
    for part in [p for p in keypath.split("\\") if p]:
        nxt = h.hivex_node_get_child(hive, node, part.encode())
        if not nxt:
            sys.exit("subkey not found: %s" % part)
        node = nxt
    buf = ctypes.create_string_buffer(blob, len(blob))
    val = HiveSetValue(name.encode(), regtype, len(blob),
                       ctypes.cast(buf, ctypes.c_void_p))
    if h.hivex_node_set_value(hive, node, ctypes.byref(val), 0) != 0:
        sys.exit("set_value failed")
    if h.hivex_commit(hive, None, 0) != 0:
        sys.exit("commit failed")
    h.hivex_close(hive)
    print("ok: %s\\%s (%s) = %r" % (keypath, name, kind, vals))


if __name__ == "__main__":
    main()
