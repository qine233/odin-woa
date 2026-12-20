#!/usr/bin/env python3
"""Dump the miniport's durable note trail (REG_BINARY value "log" under
...\\Services\\Q2qA660Pnp\\EarlyDiag) from a harvested SYSTEM hive.

usage: diagext.py <hive> [keypath]
"""
import ctypes
import sys

KEYPATH = r"ControlSet001\Services\Q2qA660Pnp\EarlyDiag"

lib = ctypes.CDLL("/opt/homebrew/opt/hivex/lib/libhivex.0.dylib")
lib.hivex_open.restype = ctypes.c_void_p
lib.hivex_open.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.c_int, ctypes.c_int]
lib.hivex_root.restype = ctypes.c_size_t
lib.hivex_root.argtypes = [ctypes.c_void_p]
lib.hivex_node_get_child.restype = ctypes.c_size_t
lib.hivex_node_get_child.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_char_p]
lib.hivex_node_values.restype = ctypes.POINTER(ctypes.c_size_t)
lib.hivex_node_values.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
lib.hivex_value_key.restype = ctypes.c_char_p
lib.hivex_value_key.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
lib.hivex_value_value.restype = ctypes.c_void_p
lib.hivex_value_value.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                  ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_size_t)]
lib.hivex_close.argtypes = [ctypes.c_void_p]


def main():
    hive = sys.argv[1]
    keypath = sys.argv[2] if len(sys.argv) > 2 else KEYPATH
    h = lib.hivex_open(hive.encode(), 0, 0, 0)
    if not h:
        print("open failed")
        return 1
    node = lib.hivex_root(h)
    for part in keypath.split("\\"):
        if not part:
            continue
        node = lib.hivex_node_get_child(h, node, part.encode())
        if not node:
            print("KEY NOT FOUND at:", part)
            lib.hivex_close(h)
            return 2
    vals = lib.hivex_node_values(h, node)
    found = False
    if vals:
        i = 0
        while vals[i]:
            v = vals[i]
            name = (lib.hivex_value_key(h, v) or b"").decode("utf-8", "replace")
            t = ctypes.c_int()
            ln = ctypes.c_size_t()
            p = lib.hivex_value_value(h, v, ctypes.byref(t), ctypes.byref(ln))
            data = ctypes.string_at(p, ln.value) if p else b""
            if name == "log":
                found = True
                txt = data.decode("utf-8", "replace")
                print("== EarlyDiag\\log  (%d bytes)" % len(data))
                print(txt.replace("\r\n", "\n"))
            i += 1
    if not found:
        print("no value 'log' in", keypath)
    lib.hivex_close(h)
    return 0


if __name__ == "__main__":
    sys.exit(main())
