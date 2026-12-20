#!/usr/bin/env python3
"""cpio_filter.py -- stream a 'newc' cpio (optionally gzip'd) keeping only
directories, regular files and symlinks.

Why: the C: backup contains FIFOs / device nodes.  busybox cpio on the phone
tries to open() a FIFO while extracting and blocks forever in fifo_open
(observed: cpio pid state=S wchan=fifo_open after ~5000 entries).  Windows
does not need those entries, so drop every other file type and re-emit a
valid newc stream on stdout.

Usage: python3 tools/cpio_filter.py backup/odin-c.cpio.gz | (cd /mnt/win && cpio -idmu)
"""
import gzip
import sys

KEEP = {0o040000, 0o100000, 0o120000}   # dir, regular, symlink
CHUNK = 1 << 20


def copy(fin, fout, n):
    while n > 0:
        b = fin.read(min(CHUNK, n))
        if not b:
            raise SystemExit("short read")
        fout.write(b)
        n -= len(b)


def skip(fin, n):
    while n > 0:
        b = fin.read(min(CHUNK, n))
        if not b:
            raise SystemExit("short read")
        n -= len(b)


def main():
    src = sys.argv[1]
    fin = gzip.open(src, "rb") if src.endswith(".gz") else open(src, "rb")
    fout = sys.stdout.buffer
    kept = dropped = 0
    while True:
        hdr = fin.read(110)
        if len(hdr) < 110:
            break
        if hdr[:6] != b"070701":
            raise SystemExit("not a newc archive at %r" % hdr[:6])
        mode = int(hdr[14:22], 16)
        filesize = int(hdr[54:62], 16)
        namesize = int(hdr[94:102], 16)
        name = fin.read(namesize)
        npad = (-(110 + namesize)) % 4
        skip(fin, npad)
        name_s = name.rstrip(b"\x00")
        dsize_pad = (-filesize) % 4
        if name_s == b"TRAILER!!!":
            fout.write(hdr)
            fout.write(name)
            fout.write(b"\x00" * npad)
            break
        if (mode & 0o170000) in KEEP:
            fout.write(hdr)
            fout.write(name)
            fout.write(b"\x00" * npad)
            copy(fin, fout, filesize)
            skip(fin, dsize_pad)          # consume the input's 4-byte padding
            fout.write(b"\x00" * dsize_pad)
            kept += 1
        else:
            skip(fin, filesize + dsize_pad)
            dropped += 1
    fout.flush()
    print("cpio_filter: kept=%d dropped=%d" % (kept, dropped), file=sys.stderr)


if __name__ == "__main__":
    main()
