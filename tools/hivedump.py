#!/usr/bin/env python3
"""Generic hive dumper via ctypes libhivex. Usage: hivedump.py <hive> [keypath...]
Prints keys/values recursively (depth-limited) so BCD objects can be inspected."""
import ctypes, sys, binascii

lib = ctypes.CDLL("/opt/homebrew/opt/hivex/lib/libhivex.0.dylib")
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
lib.hivex_node_get_child.restype = ctypes.c_size_t
lib.hivex_node_get_child.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_char_p]
lib.hivex_value_key.restype = ctypes.c_char_p
lib.hivex_value_key.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
lib.hivex_value_value.restype = ctypes.c_void_p
lib.hivex_value_value.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                  ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_size_t)]
lib.hivex_close.argtypes = [ctypes.c_void_p]

TYPES = {0: "REG_NONE", 1: "REG_SZ", 2: "REG_EXPAND_SZ", 3: "REG_BINARY", 4: "REG_DWORD",
         5: "REG_DWORD_BE", 7: "REG_MULTI_SZ", 11: "REG_QWORD", 0xFFFF0012: "DEVPROP_STRING"}


def fmt(t, data):
    if t in (1, 2, 6):
        try:
            return data.decode("utf-16-le").rstrip("\x00")
        except Exception:
            return repr(data)
    if t == 4 and len(data) >= 4:
        return str(int.from_bytes(data[:4], "little"))
    if t == 11 and len(data) >= 8:
        return str(int.from_bytes(data[:8], "little"))
    if t == 7:
        try:
            return " | ".join(data.decode("utf-16-le").split("\x00")).strip(" |")
        except Exception:
            return repr(data)
    return binascii.hexlify(data).decode()


def walk(h, node, path, depth, maxdepth):
    vals = lib.hivex_node_values(h, node)
    i = 0
    while vals and vals[i]:
        v = vals[i]
        key = (lib.hivex_value_key(h, v) or b"").decode("latin-1")
        ln = ctypes.c_size_t(0)
        tp = ctypes.c_int(0)
        p = lib.hivex_value_value(h, v, ctypes.byref(tp), ctypes.byref(ln))
        t = tp.value
        data = ctypes.string_at(p, ln.value) if p and ln.value else b""
        if depth <= maxdepth:
            print(f"{path}  @{key} [{TYPES.get(t, hex(t))}] = {fmt(t, data)}")
        i += 1
    if depth >= maxdepth:
        return
    kids = lib.hivex_node_children(h, node)
    i = 0
    while kids and kids[i]:
        k = kids[i]
        nm = (lib.hivex_node_name(h, k) or b"").decode("latin-1")
        walk(h, k, f"{path}/{nm}", depth + 1, maxdepth)
        i += 1


if __name__ == "__main__":
    hive = sys.argv[1]
    maxdepth = int(sys.argv[2]) if len(sys.argv) > 2 else 99
    want = sys.argv[3] if len(sys.argv) > 3 else None
    h = lib.hivex_open(hive.encode(), 0, 0, 0)
    if not h:
        sys.exit("open failed")
    root = lib.hivex_root(h)
    if want:
        node = root
        for part in [p for p in want.strip("/").split("/") if p]:
            node = lib.hivex_node_get_child(h, node, part.encode())
            if not node:
                sys.exit(f"no such key: {part}")
        walk(h, node, want, 0, maxdepth)
    else:
        walk(h, root, "", 0, maxdepth)
    lib.hivex_close(h)
