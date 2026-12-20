#!/usr/bin/env python3
"""Stream-extract selected entries from a newc cpio(.gz) archive.

bsdcpio pattern semantics are easy to get wrong (a mistyped pattern can extract
the whole 25 GB), so this walks the headers itself and only writes the names
whose *prefix* matches one of the --prefix arguments on the command line.

usage: cpioextract.py <archive.cpio[.gz]> <outdir> <prefix> [prefix...]
"""
import gzip
import os
import sys


def open_in(p):
    return gzip.open(p, 'rb') if p.endswith('.gz') else open(p, 'rb')


def main():
    src, outdir = sys.argv[1], sys.argv[2]
    prefixes = tuple(sys.argv[3:])
    os.makedirs(outdir, exist_ok=True)
    fin = open_in(src)
    n_match = n_seen = 0
    while True:
        hdr = fin.read(110)
        if len(hdr) < 110 or hdr[:6] not in (b'070701', b'070702'):
            break
        f = [int(hdr[6 + 8 * i: 14 + 8 * i], 16) for i in range(13)]
        mode, size, namesize = f[1], f[6], f[11]
        name = fin.read(namesize)
        pad_hdr = (-(110 + namesize)) % 4
        fin.read(pad_hdr)
        pad_dat = (-size) % 4

        if name.rstrip(b'\0') == b'TRAILER!!!':
            break
        n_seen += 1
        rel = name.rstrip(b'\0').decode('utf-8', 'surrogateescape')
        rel = rel[2:] if rel.startswith('./') else rel.lstrip('/')

        if prefixes and not rel.startswith(prefixes):
            left = size
            while left:
                b = fin.read(min(left, 1 << 20))
                if not b:
                    break
                left -= len(b)
            fin.read(pad_dat)
            continue

        typ = (mode >> 12) & 0xF
        dst = os.path.join(outdir, rel)
        if typ == 4:                                   # directory
            os.makedirs(dst, exist_ok=True)
            left = size
            while left:
                b = fin.read(min(left, 1 << 20))
                if not b:
                    break
                left -= len(b)
            fin.read(pad_dat)
        elif typ == 8:                                 # regular file
            os.makedirs(os.path.dirname(dst) or outdir, exist_ok=True)
            left = size
            with open(dst, 'wb') as fo:
                while left:
                    b = fin.read(min(left, 1 << 20))
                    if not b:
                        break
                    fo.write(b)
                    left -= len(b)
            fin.read(pad_dat)
        else:                                          # symlink / dev / fifo
            data = fin.read(size)
            fin.read(pad_dat)
            if typ == 10:
                try:
                    os.symlink(data.decode('utf-8', 'surrogateescape'), dst)
                except OSError:
                    pass
        n_match += 1
        sys.stderr.write("  extracted %s (%d B)\n" % (rel, size))

    sys.stderr.write("matched %d of %d entries\n" % (n_match, n_seen))


if __name__ == '__main__':
    main()
