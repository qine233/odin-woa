#!/usr/bin/env python3
"""Scan (and optionally sanitise) a newc cpio archive stream for entries whose
type is not regular/dir/symlink.

toybox `cpio -id` blocks forever in fifo_open() when the archive contains a
FIFO/device node (measured: pid blocked in fifo_open+0x180, zero disk writes),
so the archive has to be rewritten with those entries demoted to empty regular
files before the device can extract it.

usage:
  cpiofix.py <in.cpio[.gz]>                 # scan only, print histogram
  cpiofix.py <in.cpio[.gz]> <out.cpio.gz>   # rewrite
  cpiofix.py <in.cpio[.gz]> -               # rewrite to stdout (gzip level 1)

Type field = (mode >> 12) & 0xF, in OCTAL digit terms: 1 FIFO, 2 CHR, 4 DIR,
6 BLK, 8 REG, 10 LNK, 12 SOCK  -- note as plain integers that is 1,2,4,6,8,10,12.
"""
import collections
import gzip
import sys
import time

TYPES = {1: 'FIFO', 2: 'CHR', 4: 'DIR', 6: 'BLK', 8: 'REG', 10: 'LNK', 12: 'SOCK'}
BAD = ('FIFO', 'CHR', 'BLK', 'SOCK')
TAIL = collections.deque(maxlen=25)


def open_in(p):
    return gzip.open(p, 'rb') if p.endswith('.gz') else open(p, 'rb')


def out_stream(dst):
    if dst == '-':
        return gzip.GzipFile(fileobj=sys.stdout.buffer, mode='wb', compresslevel=1), False
    return gzip.open(dst, 'wb', compresslevel=1), True


def main():
    src = sys.argv[1]
    dst = sys.argv[2] if len(sys.argv) > 2 else None
    fin = open_in(src)
    fout, need_close = (None, False)
    if dst:
        fout, need_close = out_stream(dst)

    stats, odd = {}, []
    n_entries = n_bytes = 0
    t0 = last = time.time()

    while True:
        hdr = fin.read(110)
        if len(hdr) < 110:
            sys.stderr.write("short/truncated header at end of stream\n")
            break
        if hdr[:6] not in (b'070701', b'070702'):
            sys.stderr.write("bad magic %r, aborting\n" % hdr[:6])
            break
        f = [int(hdr[6 + 8 * i: 14 + 8 * i], 16) for i in range(13)]
        ino, mode, uid, gid, nlink, mtime, size = f[0:7]
        devmaj, devmin, rdevmaj, rdevmin, namesize, check = f[7:13]
        name = fin.read(namesize)
        pad_hdr = (-(110 + namesize)) % 4
        fin.read(pad_hdr)
        pad_dat = (-size) % 4

        if name.rstrip(b'\0') == b'TRAILER!!!':
            if fout:
                fout.write(hdr)
                fout.write(name)
                fout.write(b'\0' * pad_hdr)
            break

        typ = TYPES.get((mode >> 12) & 0xF, 'UNK%d' % ((mode >> 12) & 0xF))
        stats[typ] = stats.get(typ, 0) + 1
        n_entries += 1
        TAIL.append((typ, name.rstrip(b'\0').decode('utf-8', 'replace'), size))
        bad = typ in BAD or typ.startswith('UNK')

        if bad and len(odd) < 40:
            odd.append((typ, name.rstrip(b'\0').decode('utf-8', 'replace'), oct(mode), size))

        if fout:
            if bad:
                nh = ('070701' + ''.join('%08X' % x for x in (
                    ino, 0o100644, uid, gid, 1, mtime, 0,
                    devmaj, devmin, 0, 0, namesize, 0))).encode()
                fout.write(nh)
                fout.write(name)
                fout.write(b'\0' * pad_hdr)
                # demoted to empty regular file: drop the payload too
                left = size
                while left:
                    b = fin.read(min(left, 1 << 20))
                    if not b:
                        break
                    left -= len(b)
                fin.read(pad_dat)
            else:
                fout.write(hdr)
                fout.write(name)
                fout.write(b'\0' * pad_hdr)
                left = size
                while left:
                    b = fin.read(min(left, 1 << 20))
                    if not b:
                        break
                    fout.write(b)
                    left -= len(b)
                fin.read(pad_dat)
                fout.write(b'\0' * pad_dat)
            n_bytes += size
        else:
            left = size
            while left:
                b = fin.read(min(left, 1 << 20))
                if not b:
                    break
                left -= len(b)
            fin.read(pad_dat)
            n_bytes += size

        now = time.time()
        if now - last > 15:
            last = now
            sys.stderr.write("  %d entries, %.1f GB payload, %.0fs\n"
                             % (n_entries, n_bytes / 1e9, now - t0))

    if fout and need_close:
        fout.close()
    elif fout:
        fout.flush()
        try:
            fout.close()
        except Exception:
            pass
        sys.stdout.buffer.flush()

    sys.stderr.write("types: %r\n" % stats)
    sys.stderr.write("total entries %d, payload %.2f GB, %.0fs\n"
                     % (n_entries, n_bytes / 1e9, time.time() - t0))
    for t in odd:
        sys.stderr.write("  odd: %r\n" % (t,))
    if len(odd) >= 40:
        sys.stderr.write("  (truncated odd list)\n")
    sys.stderr.write("last entries in stream:\n")
    for t in TAIL:
        sys.stderr.write("  tail: %r\n" % (t,))


if __name__ == '__main__':
    main()
