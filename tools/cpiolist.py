#!/usr/bin/env python3
"""List names inside a .cpio.gz (newc) without extracting.

usage: cpiolist.py ARCHIVE.gz  > names.txt
Names are printed without the leading "./".
"""
import sys
import gzip
import struct

MAGIC = b"070701"


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    with gzip.open(sys.argv[1], "rb") as fin:
        while True:
            hdr = fin.read(110)
            if len(hdr) < 110:
                break
            if hdr[:6] != MAGIC:
                print("bad magic at %d" % fin.tell(), file=sys.stderr)
                return 1
            f = [int(hdr[6 + 8 * i:14 + 8 * i], 16) for i in range(13)]
            mode, size, namesize = f[1], f[6], f[11]
            name = fin.read(namesize).rstrip(b"\x00").decode("utf-8", "replace")
            pad = (-(110 + namesize)) % 4
            if pad:
                fin.read(pad)
            if name == "TRAILER!!!":
                break
            if mode & 0o170000 != 0o040000:          # skip directories
                print(name[2:] if name.startswith("./") else name)
            skip = size + ((-size) % 4)
            while skip:
                chunk = fin.read(min(skip, 1 << 20))
                if not chunk:
                    return 0
                skip -= len(chunk)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
