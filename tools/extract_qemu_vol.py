#!/usr/bin/env python3
"""Extract the Windows NTFS partition out of the QEMU-built odin disk image.

The QEMU target disk is plain GPT with 512-byte logical sectors, so we can parse the
header ourselves and slice the Basic Data partition out, then let 7-Zip read the raw
NTFS volume (no mounting needed, works even for 4K-cluster NTFS).
"""
import json
import os
import struct
import subprocess
import sys

img = sys.argv[1] if len(sys.argv) > 1 else "win25-work/odin-win25.img"
out = sys.argv[2] if len(sys.argv) > 2 else "/tmp/win25-vol.img"
ss = 512

with open(img, "rb") as f:
    f.seek(ss)
    h = f.read(92)
    if h[:8] != b"EFI PART":
        sys.exit("no GPT at LBA1")
    ent_lba = struct.unpack_from("<Q", h, 72)[0]
    n = struct.unpack_from("<I", h, 80)[0]
    esz = struct.unpack_from("<I", h, 84)[0]
    f.seek(ent_lba * ss)
    parts = []
    for i in range(n):
        e = f.read(esz)
        if e[:16] == b"\x00" * 16:
            continue
        name = e[56:128].decode("utf-16le").rstrip("\x00")
        first, last = struct.unpack_from("<QQ", e, 32)
        parts.append((name, first * ss, (last - first + 1) * ss))

for name, off, size in parts:
    print(f"{name:32s} off={off:>12d} size={size/1e9:.2f} GB")

win = [p for p in parts if "Basic" in p[0] or p is parts[-1]][0]
name, off, size = win
print(f"selected: {name}")
cmd = ["dd", f"if={img}", f"of={out}", "bs=1m",
       f"skip={off // (1024*1024)}", f"count={size // (1024*1024)}"]
print(" ".join(cmd))
subprocess.run(cmd, check=True)
with open(out, "rb") as f:
    bs = f.read(512)
print("oem:", bs[3:11])
print(json.dumps({"volimg": out, "size": size}))
