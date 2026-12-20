#!/usr/bin/env python3
"""Extract the odinprimer RAM log from a Windows kernel dump.

The primer keeps its samples in a 16 KB non-paged buffer.  Long runs of
"TAG=0x........\\r\\n" are easy to spot, so the dump is scanned for a known
marker and the printable run around it is printed.

usage: dumplog.py <MEMORY.DMP> [--all]
"""
import sys

MARKERS = (b"P_entry=", b"P_return=", b"P_start=")


def runs(data, start, back=64, fwd=20000):
    lo = max(0, start - back)
    hi = min(len(data), start + fwd)
    out = bytearray()
    for ch in data[lo:hi]:
        if ch == 0x0D or ch == 0x0A or 0x20 <= ch < 0x7F:
            out.append(ch)
        elif ch == 0:
            out.append(0x0A)
        else:
            break
    return bytes(out)


def main():
    path = sys.argv[1]
    with open(path, "rb") as f:
        data = f.read()
    hits = []
    for m in MARKERS:
        i = data.find(m)
        while i != -1:
            hits.append((i, m))
            i = data.find(m, i + 1)
    if not hits:
        print("no primer marker found in %d bytes" % len(data))
        return 1
    hits.sort()
    seen = set()
    for off, m in hits:
        if off in seen:
            continue
        seen.add(off)
        print("--- marker %s at 0x%08X" % (m.decode(), off))
        txt = runs(data, off)
        print(txt.decode("ascii", "replace").replace("\r\n", "\n"))
        print("--- end (len %d)" % len(txt))
    return 0


if __name__ == "__main__":
    sys.exit(main())
