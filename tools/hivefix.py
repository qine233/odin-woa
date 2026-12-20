#!/usr/bin/env python3
"""hivefix.py -- make SECURITY / DEFAULT / SAM clean again before a boot.

Why: every experimental round ends in our own bugcheck (0xDEAD0003), which leaves
the volume dirty; the next boot then replays the transaction logs of these three
hives and, when that replay fails, dies with 0xC0000218 ("the registry cannot
load the hive") -- the blue screen seen on r223/r224/r226 at ~11 s and the reason
r225 could only run after a manual restore.

Rule used here: a hive whose two $SEQ numbers disagree is dirty.  For the three
hives we never modify intentionally, the cheapest deterministic fix is to put the
cfgstage/ copy back and delete its .LOG1/.LOG2 so no replay is attempted at all.

Usage: python3 tools/hivefix.py            # fix, print what it did
       python3 tools/hivefix.py --check    # only report
The volume must already be mounted read-write at /mnt/win.
"""
import os
import struct
import subprocess
import sys

HIVES = ["SECURITY", "DEFAULT", "SAM"]
DEVCFG = "/mnt/win/Windows/System32/config"


def adb(*args, **kw):
    return subprocess.run(["adb", *args], capture_output=True, text=True, **kw)


def device_seq(name):
    """Read the two $SEQ dwords out of the device copy (head 4 KiB over adb)."""
    p = f"{DEVCFG}/{name}"
    r = adb("shell", f"dd if={p} bs=512 count=1 2>/dev/null | od -An -tx1 -N8")
    if r.returncode != 0 or not r.stdout.strip():
        return None
    hexs = r.stdout.split()
    if len(hexs) < 8 or "".join(hexs[:4]).lower() != "72656766":   # 'regf'
        return None
    raw = bytes(int(b, 16) for b in hexs[4:8])
    return struct.unpack("<I", raw)[0]


def adb_seq(name):
    """$SEQ primary only, via a shell expression (od is always present in TWRP)."""
    p = f"{DEVCFG}/{name}"
    r = adb("shell", f"od -An -tu4 -j4 -N4 {p} 2>/dev/null")
    out = r.stdout.strip()
    return int(out) if out.isdigit() else None


def remote_seq_tuple(name):
    p = f"{DEVCFG}/{name}"
    r = adb("shell", f"od -An -tu4 -j4 -N8 {p} 2>/dev/null | tr -s ' '")
    parts = r.stdout.split()
    if len(parts) < 2:
        return None
    try:
        return int(parts[0]), int(parts[1])
    except ValueError:
        return None


def local_seq(path):
    with open(path, "rb") as f:
        head = f.read(12)
    if head[:4] != b"regf":
        return None
    return struct.unpack_from("<II", head, 4)


def main():
    check_only = "--check" in sys.argv
    fixed = []
    for name in HIVES:
        src = os.path.join("cfgstage", name)
        if not os.path.exists(src):
            print(f"   {name}: cfgstage copy missing, skipped")
            continue
        dev = remote_seq_tuple(name)
        if dev is None:
            print(f"   {name}: cannot read device copy")
            continue
        dirty = dev[0] != dev[1]
        print(f"   {name}: device seq {dev[0]}/{dev[1]} -> {'DIRTY' if dirty else 'clean'}")
        if not dirty or check_only:
            continue
        r = adb("push", src, f"{DEVCFG}/{name}")
        ok_push = r.returncode == 0
        adb("shell", f"rm -f {DEVCFG}/{name}.LOG1 {DEVCFG}/{name}.LOG2")
        after = remote_seq_tuple(name)
        print(f"      re-staged from cfgstage ({'push ok' if ok_push else 'PUSH FAILED'}), "
              f"logs dropped, seq now {after[0]}/{after[1]}" if after else
              f"      re-staged ({'push ok' if ok_push else 'PUSH FAILED'})")
        fixed.append(name)
    adb("shell", "sync")
    print(f"   fixed {len(fixed)}: {', '.join(fixed) if fixed else 'none'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
