#!/usr/bin/env python3
"""Apply the LMH interrupt-mask fix to qcpep8350.sys (SM8350), ported from
agcarbajo/Port-Windows-11-Galaxy-Z-Fold3 drivers/tools/make_pep_lmh.py.

The Lahaina/Kona PEP programs the LMH (limits management) interrupt masks for
GSIV 62/63 with values that cause an interrupt storm on SM8350 Windows
(DPC_WATCHDOG_VIOLATION 0x133, and on odin the APC/0xCA path during GPU start).
Three ARM64 `mov` immediates are corrected; nothing else changes.

The Authenticode signature and PE checksum are cleared, so the output must be
signed again with the test certificate.

Usage: python tools/pep_lmh.py <input.sys> <output.sys>
"""
import hashlib
import struct
import sys

PATCHES = (
    (0x71C24, 0x52B00008, 0x52A80008),
    (0x71C38, 0x52800028, 0x52B00008),
    (0x71C40, 0x52800108, 0x52800088),
)


def rva_offset(raw, rva):
    pe = struct.unpack_from('<I', raw, 0x3C)[0]
    count = struct.unpack_from('<H', raw, pe + 6)[0]
    optional = struct.unpack_from('<H', raw, pe + 20)[0]
    for index in range(count):
        base, size, offset = struct.unpack_from('<III', raw, pe + 24 + optional + index * 40 + 12)
        if base <= rva and rva + 4 <= base + size:
            return offset + rva - base
    raise ValueError('RVA %#x outside file-backed sections' % rva)


def unsigned_image(raw):
    pe = struct.unpack_from('<I', raw, 0x3C)[0]
    if raw[:2] != b'MZ' or raw[pe:pe + 4] != b'PE\0\0' or struct.unpack_from('<H', raw, pe + 4)[0] != 0xAA64:
        raise ValueError('Not an ARM64 PE image')
    certificate, size = struct.unpack_from('<II', raw, pe + 24 + 144)
    result = bytearray(raw[:certificate] if size else raw)
    result[pe + 24 + 64:pe + 24 + 68] = bytes(4)      # CheckSum
    result[pe + 24 + 144:pe + 24 + 152] = bytes(8)    # Certificate table directory
    return result


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    raw = open(sys.argv[1], 'rb').read()
    result = unsigned_image(raw)
    for rva, before, after in PATCHES:
        offset = rva_offset(raw, rva)
        got = struct.unpack_from('<I', raw, offset)[0]
        if got == after:
            print('RVA %#x already patched' % rva)
            continue
        if got != before:
            sys.exit('Instruction mismatch at RVA %#x: %#x' % (rva, got))
        struct.pack_into('<I', result, offset, after)
        print('RVA %#x: %#010x -> %#010x' % (rva, before, after))
    open(sys.argv[2], 'wb').write(result)
    print('in  sha256', hashlib.sha256(raw).hexdigest())
    print('out sha256', hashlib.sha256(result).hexdigest())


if __name__ == '__main__':
    main()
