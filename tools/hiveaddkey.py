#!/usr/bin/env python3
"""hiveaddkey.py - create a key path (with intermediates) and set values.

hivexsh cannot mkdir; hivex_node_add_child can.  Value types pass through
untouched, so REG_SZ / REG_DWORD / DEVPROP all work.

Real signature (hivex.h:157):
    int hivex_node_set_value (hive_h *h, hive_node_h node,
                              const hive_set_value *val, int flags);
    struct hive_set_value { char *key; hive_type t; size_t len; char *value; };

  usage: hiveaddkey.py <hive> <key/path/with/slashes> [name=type:value ...]
     type: sz | expand | dword | qword | hex
"""
import ctypes, sys

lib = ctypes.CDLL("/opt/homebrew/opt/hivex/lib/libhivex.0.dylib")


class SetValue(ctypes.Structure):
    _fields_ = [("key", ctypes.c_char_p),
                ("t", ctypes.c_int),
                ("len", ctypes.c_size_t),
                ("value", ctypes.c_char_p)]


lib.hivex_open.restype = ctypes.c_void_p
lib.hivex_open.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.c_int, ctypes.c_int]
lib.hivex_root.restype = ctypes.c_size_t
lib.hivex_root.argtypes = [ctypes.c_void_p]
lib.hivex_node_get_child.restype = ctypes.c_size_t
lib.hivex_node_get_child.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_char_p]
lib.hivex_node_add_child.restype = ctypes.c_size_t
lib.hivex_node_add_child.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_char_p]
lib.hivex_node_set_value.restype = ctypes.c_int
lib.hivex_node_set_value.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                     ctypes.POINTER(SetValue), ctypes.c_int]
lib.hivex_commit.restype = ctypes.c_int
lib.hivex_commit.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
lib.hivex_node_add_child.restype = ctypes.c_size_t
lib.hivex_node_add_child.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_char_p]
lib.hivex_commit.restype = ctypes.c_int
lib.hivex_commit.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
lib.hivex_close.argtypes = [ctypes.c_void_p]


def main():
    hive, keypath = sys.argv[1], sys.argv[2]
    assigns = sys.argv[3:]
    h = lib.hivex_open(hive.encode(), 0, 0, 4)  # HIVEX_OPEN_WRITE
    if not h:
        sys.exit("open failed")
    node = lib.hivex_root(h)
    for part in [p for p in keypath.strip("/").split("/") if p]:
        nxt = lib.hivex_node_get_child(h, node, part.encode())
        if not nxt:
            nxt = lib.hivex_node_add_child(h, node, part.encode())
            print(f"  + key {part}")
            if not nxt:
                sys.exit(f"add_child failed at {part}")
        else:
            print(f"  = key {part}")
        node = nxt

    for a in assigns:
        name, spec = a.split("=", 1)
        typ, val = spec.split(":", 1)
        if typ == "sz":
            data = (val + "\0").encode("utf-16-le"); t = 1
        elif typ == "expand":
            data = (val + "\0").encode("utf-16-le"); t = 2
        elif typ == "dword":
            data = int(val, 0).to_bytes(4, "little"); t = 4
        elif typ == "qword":
            data = int(val, 0).to_bytes(8, "little"); t = 11
        elif typ == "hex":
            data = bytes.fromhex(val); t = 3
        else:
            sys.exit(f"bad type {typ}")
        sv = SetValue(name.encode(), t, len(data), data)
        rc = lib.hivex_node_set_value(h, node, ctypes.byref(sv), 0)
        print(f"  set {name} [{typ}] = {val}  rc={rc}")
        if rc < 0:
            sys.exit("set_value failed")

    rc = lib.hivex_commit(h, None, 0)
    print(f"  commit rc={rc}")
    lib.hivex_close(h)
    sys.exit(0 if rc == 0 else 1)


if __name__ == "__main__":
    main()
