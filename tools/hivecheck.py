#!/usr/bin/env python3
"""hivecheck.py -- validate the Windows/System32/config hives sitting on the device.

Why: r223/r224 showed a 0xC0000218-class blue screen (cannot load registry file).
The staging copies in cfgstage/ all open cleanly in hivex, so if a device copy
fails to open (or its sequence numbers disagree) we know exactly which file the
boot is choking on, instead of guessing.

Usage: python3 tools/hivecheck.py <logs/rNNN>       # after rr.sh has harvested SYSTem
       python3 tools/hivecheck.py --local cfgstage  # check a local directory
"""
import ctypes
import os
import struct
import subprocess
import sys

LIB = ctypes.CDLL("/opt/homebrew/opt/hivex/lib/libhivex.0.dylib")
LIB.hivex_open.restype = ctypes.c_void_p
LIB.hivex_open.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.c_int, ctypes.c_int]
LIB.hivex_root.restype = ctypes.c_size_t
LIB.hivex_root.argtypes = [ctypes.c_void_p]
LIB.hivex_node_children.restype = ctypes.POINTER(ctypes.c_size_t)
LIB.hivex_node_children.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
LIB.hivex_close.restype = ctypes.c_int
LIB.hivex_close.argtypes = [ctypes.c_void_p]

HIVES = ["SYSTEM", "SOFTWARE", "COMPONENTS", "SAM", "SECURITY", "DEFAULT",
         "DRIVERS", "ELAM", "BBI", "BCD-Template"]


def seq(path):
    """(primary, secondary) sequence numbers, plus the 0x1c checksum of the base block."""
    try:
        with open(path, "rb") as f:
            head = f.read(0x200)
    except OSError:
        return None
    if len(head) < 0x200 or head[:4] != b"regf":
        return ("no-regf", None)
    return struct.unpack_from("<II", head, 4)


def openable(path):
    h = LIB.hivex_open(path.encode(), 0, 0, 0)
    if not h:
        return None
    try:
        root = LIB.hivex_root(h)
        kids = LIB.hivex_node_children(h, root)
        n = 0
        while kids[n]:
            n += 1
        return n
    finally:
        LIB.hivex_close(h)


def check(path):
    size = os.path.getsize(path) if os.path.exists(path) else 0
    s = seq(path)
    kids = openable(path) if size else None
    return size, s, kids


def report(title, getpath):
    print(f"== {title}")
    print(f"{'hive':14s} {'size':>9s}  {'seq(primary/secondary)':>22s}  root_children  verdict")
    for name in HIVES:
        p = getpath(name)
        if p is None or not os.path.exists(p):
            print(f"{name:14s} {'-':>9s}  {'-':>22s}  {'-':>13s}  MISSING")
            continue
        size, s, kids = check(p)
        if not s:
            verdict = "EMPTY/UNREADABLE"
        elif s[0] == "no-regf":
            verdict = "NO regf SIGNATURE"
        elif kids is None:
            verdict = "HIVE OPEN FAILED"
        elif s[1] is not None and s[0] != s[1]:
            verdict = "DIRTY (needs log replay)"
        else:
            verdict = "ok"
        seqs = f"{s[0]}/{s[1]}" if s and s[1] is not None else str(s)
        print(f"{name:14s} {size:>9d}  {seqs:>22s}  {str(kids):>13s}  {verdict}")
    # stale logs next to a freshly pushed hive are a classic 0xC0000218 source
    print("-- log files present:")
    d = os.path.dirname(getpath(HIVES[0]))
    for f in sorted(os.listdir(d)):
        if ".LOG" in f.upper() or f.endswith(".blf"):
            print(f"   {f}  {os.path.getsize(os.path.join(d, f))} B")


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 1
    if sys.argv[1] == "--local":
        d = sys.argv[2]
        report(f"local {d}", lambda n: os.path.join(d, n))
        return 0
    # device mode: pull every hive plus the log files into <round>/configdump
    dest = os.path.join(sys.argv[1], "configdump")
    os.makedirs(dest, exist_ok=True)
    subprocess.run(["adb", "shell", "mkdir -p /mnt/win; "
                    "mountpoint -q /mnt/win || mount.ntfs -o ro /dev/block/by-name/win /mnt/win"],
                   check=False)
    names = HIVES + ["SYSTEM.LOG2", "SYSTEM~2.LOG", "SOFTWARE.LOG1", "SOFTWARE.LOG2",
                     "DEFAULT.LOG1", "SAM.LOG1", "SECURITY.LOG1", "ELAM.LOG1"]
    for n in names:
        subprocess.run(["adb", "pull", f"/mnt/win/Windows/System32/config/{n}",
                        os.path.join(dest, n)], check=False,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    report(f"device {sys.argv[1]}", lambda n: os.path.join(dest, n))

    # compare against the archive originals we trust
    print("== vs cfgstage (trusted originals)")
    for name in HIVES:
        a = os.path.join("cfgstage", name)
        b = os.path.join(dest, name)
        if not (os.path.exists(a) and os.path.exists(b)):
            continue
        sa, sb = os.path.getsize(a), os.path.getsize(b)
        same = open(a, "rb").read(0x200) == open(b, "rb").read(0x200)
        print(f"   {name:14s} cfg={sa:>9d} dev={sb:>9d} " +
              ("base-block identical" if same else "base-block DIFFERS")
              + ("" if sa == sb else f"   size delta {sb - sa:+d}"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
