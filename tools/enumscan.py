#!/usr/bin/env python3
"""Scan Enum\ACPI\<HID>\<instance> for Service/ConfigFlags/Driver, print ones matching regex."""
import ctypes, sys, re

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

h = lib.hivex_open(sys.argv[1].encode(), 0, 0, 0)
pat = re.compile(sys.argv[2] if len(sys.argv) > 2 else "QCDX", re.I)


def walk(h, node, path, depth):
    if depth == 0:
        return [(path, node)]
    out = []
    n = lib.hivex_node_children(h, node)
    i = 0
    while n[i]:
        name = lib.hivex_node_name(h, n[i]).decode("utf-8", "replace")
        out += walk(h, n[i], path + "\\" + name, depth - 1)
        i += 1
    return out


def vals(h, node):
    d = {}
    nv = lib.hivex_node_values(h, node)
    i = 0
    while nv[i]:
        k = lib.hivex_value_key(h, nv[i])
        t = ctypes.c_int()
        l = ctypes.c_size_t()
        p = lib.hivex_value_value(h, nv[i], ctypes.byref(t), ctypes.byref(l))
        raw = ctypes.string_at(p, l.value) if l.value else b""
        try:
            s = raw.decode("utf-16-le").rstrip("\x00") if t.value in (1, 2, 7) else raw.hex()
        except Exception:
            s = raw.hex()
        d[k.decode("utf-8", "replace") if k else "?"] = s
        i += 1
    return d


root = lib.hivex_root(h)
base = root
for part in ["ControlSet001", "Enum", "ACPI"]:
    base = lib.hivex_node_get_child(h, base, part.encode())
    if not base:
        sys.exit("key not found: " + part)

for path, node in walk(h, base, "Enum\\ACPI", 2):
    v = vals(h, node)
    blob = " ".join(str(x) for x in v.values())
    if pat.search(blob) or pat.search(path):
        print("==", path)
        for k in sorted(v):
            print("   ", k, "=", v[k][:200])
