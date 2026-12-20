#!/usr/bin/env python3
"""Set a value of arbitrary REG type in an offline Windows registry hive via libhivex.

Usage: hivesettype.py <hive> <key-path> <value-name> <hex-bytes> [type]

Needed because device properties under Enum\...\Properties\{guid}\XXXX are stored with
non-REG_ types (0xFFFF0000|DEVPROP_TYPE), which hivexsh cannot write back: its
`hex(N):..` form is display-only and `hex:..` forces REG_BINARY.

Why this exists: `tools/hiveset` can only write SZ/EXPAND_SZ/DWORD/MULTI_SZ,
but `Control\\GroupOrderList\\Video` is a REG_BINARY dword array
(count, then that many tag values) and a driver whose `Tag` is missing from
that list is refused by SCM at load time (0xC000026C).
"""
import ctypes
import sys

LIB = "/opt/homebrew/opt/hivex/lib/libhivex.0.dylib"
REG_BINARY = 3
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
    if len(sys.argv) < 5:
        sys.exit(__doc__)
    path, keypath, name, hexstr = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
    vtype = int(sys.argv[5], 0) if len(sys.argv) > 5 else 3
    blob = bytes.fromhex(hexstr.replace(",", "").replace(" ", "").replace("0x", ""))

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
    val = HiveSetValue(name.encode(), vtype, len(blob),
                       ctypes.cast(buf, ctypes.c_void_p))
    if h.hivex_node_set_value(hive, node, ctypes.byref(val), 0) != 0:
        sys.exit("set_value failed")
    if h.hivex_commit(hive, None, 0) != 0:
        sys.exit("commit failed")
    h.hivex_close(hive)
    print("ok: %s\\%s type=0x%x len=%d = %s" % (keypath, name, vtype, len(blob), blob.hex()))


if __name__ == "__main__":
    main()
