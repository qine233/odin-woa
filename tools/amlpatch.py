#!/usr/bin/env python3
"""Patch fixed-length bytes inside a compiled ACPI table and re-fix the checksum.

Why: DSDT.dsl cannot be recompiled (no External() declarations -> iasl fails
with hundreds of "Object does not exist").  Every experiment so far is a
same-length binary edit: rename a 4-byte name, or overwrite a resource
descriptor with an EndTag.  The table header checksum is byte 9 (0-based) of
the table, i.e. offset 8 here, and must make the whole-table byte sum 0 mod 256.

usage:
  amlpatch.py in.aml out.aml --show 0xED28:40
  amlpatch.py in.aml out.aml --set 0xED31=79:00 [--set ...]
"""
import sys, argparse


def checksum_fix(b):
    b = bytearray(b)
    b[9] = 0
    b[9] = (-sum(b)) & 0xFF
    return bytes(b)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('inp')
    ap.add_argument('out')
    ap.add_argument('--show', help='OFFSET:LEN in hex')
    ap.add_argument('--set', action='append', default=[], help='OFFSET=hexbytes')
    a = ap.parse_args()

    data = open(a.inp, 'rb').read()
    print('in  %s  %d bytes' % (a.inp, len(data)))
    body = data[4:9] + data[9:36].replace(b'\x00', b'')  # not used, kept simple
    print('    signature=%r len=%d oem=%r' % (data[0:4], int.from_bytes(data[4:8], 'little'), data[16:22]))

    if a.show:
        off, ln = a.show.split(':')
        off = int(off, 0) if off.startswith('0x') else int(off, 16)
        ln = int(ln, 0) if ln.startswith('0x') else int(ln, 16)
        chunk = data[off:off + ln]
        for i in range(0, len(chunk), 16):
            row = chunk[i:i + 16]
            print('  %06X  %-47s  %s' % (off + i,
                                         ' '.join('%02x' % c for c in row),
                                         ''.join(chr(c) if 32 <= c < 127 else '.' for c in row)))

    if a.set:
        b = bytearray(data)
        for spec in a.set:
            off, hexs = spec.split('=')
            off = int(off, 0)
            payload = bytes.fromhex(hexs.replace(':', ' ').replace('_', ' '))
            old = data[off:off + len(payload)]
            print('patch %06X: %s -> %s' % (off, old.hex(), payload.hex()))
            b[off:off + len(payload)] = payload
        b = checksum_fix(bytes(b))
        open(a.out, 'wb').write(b)
        print('out %s  %d bytes  checksum byte=%02x  sum(mod256)=%d'
              % (a.out, len(b), b[9], sum(b) & 0xFF))


if __name__ == '__main__':
    main()
