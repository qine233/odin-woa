#!/usr/bin/env python3
"""Print values (and optionally subkey names) of a hive key.
usage: hiveget.py <hive> <Key\Path> [--sub]
"""
import ctypes, sys, binascii

lib = ctypes.CDLL("/opt/homebrew/opt/hivex/lib/libhivex.0.dylib")
lib.hivex_open.restype = ctypes.c_void_p
lib.hivex_open.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.c_int, ctypes.c_int]
lib.hivex_root.restype = ctypes.c_size_t
lib.hivex_root.argtypes = [ctypes.c_void_p]
lib.hivex_node_get_child.restype = ctypes.c_size_t
lib.hivex_node_get_child.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_char_p]
lib.hivex_node_name.restype = ctypes.c_char_p
lib.hivex_node_name.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
lib.hivex_node_children.restype = ctypes.POINTER(ctypes.c_size_t)
lib.hivex_node_children.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
lib.hivex_node_values.restype = ctypes.POINTER(ctypes.c_size_t)
lib.hivex_node_values.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
lib.hivex_value_key.restype = ctypes.c_char_p
lib.hivex_value_key.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
lib.hivex_value_value.restype = ctypes.c_void_p
lib.hivex_value_value.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                  ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_size_t)]
lib.hivex_close.argtypes = [ctypes.c_void_p]


def fmt(t, data):
    if t in (1, 2, 7, 6):
        try:
            s = data.decode("utf-16-le").rstrip("\x00")
            return s.replace("\x00", "|")
        except Exception:
            return repr(data)
    if t == 4 and len(data) >= 4:
        return "%d (0x%08x)" % (int.from_bytes(data[:4], "little"), int.from_bytes(data[:4], "little"))
    if t == 11 and len(data) >= 8:
        return str(int.from_bytes(data[:8], "little"))
    if t == 3:
        return binascii.hexlify(data).decode()[:160] + ("..." if len(data) > 80 else "")
    return repr(data)


h = lib.hivex_open(sys.argv[1].encode(), 0, 0, 0)
if not h:
    print("open failed"); sys.exit(1)
node = lib.hivex_root(h)
for part in sys.argv[2].split("\\"):
    if not part:
        continue
    node = lib.hivex_node_get_child(h, node, part.encode())
    if not node:
        print("KEY NOT FOUND at:", part); sys.exit(2)

print("== %s" % sys.argv[2])
vals = lib.hivex_node_values(h, node)
if vals:
    i = 0
    while vals[i]:
        v = vals[i]
        name = lib.hivex_value_key(h, v).decode()
        t = ctypes.c_int(0); ln = ctypes.c_size_t(0)
        p = lib.hivex_value_value(h, v, ctypes.byref(t), ctypes.byref(ln))
        data = ctypes.string_at(p, ln.value) if (p and ln.value) else b""
        print("  %-45s [%d] %s" % (name, t.value, fmt(t.value, data)))
        i += 1
if "--sub" in sys.argv:
    ch = lib.hivex_node_children(h, node)
    if ch:
        i = 0
        while ch[i]:
            print("  <sub> %s" % lib.hivex_node_name(h, ch[i]).decode())
            i += 1
lib.hivex_close(h)
