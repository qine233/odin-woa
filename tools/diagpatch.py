#!/usr/bin/env python3
"""odin diag patch: make qcdxkm8350's AddDevice report *which* sub-step failed.

Only `mov wN, #-0x3fffffff` collapse sites (and one status literal) are changed to
distinct negative values, so PnP's ProblemStatus identifies the failing step:

  B 0xFFFEFFFF  AcpiBaseFile load (0x2e4a28 phase 0) failed
  E 0xFFFDFFFF  AcpiExtFile  load (0x2e4a28 phase 1) failed
  I 0xFFFCFFFF  PEP step: IoBuildSynchronousFsdRequest returned NULL
  Q 0xFFFBFFFF  PEP step: QI ok but interface rejected (Size > 0x30 / +0x28 == NULL)
  M 0xFFFAFFFF  PEP step: GPMD array allocation failed
  C 0xFFF7FFFF  PEP interface fn (iface+0x28) returned an error
  O 0xFFF8FFFF  IoGetDeviceObjectPointer(\Device\QCOM_PEPDriver) failed
  S 0xFFF0FFFF  "success" exit forced to fail: AddDevice body completed OK

Nothing else is touched; every other status keeps the original semantics.
"""
import struct, sys

SRC = 'out/odin-gpu-pkg/qcdxkm8350.sys'
DST = 'out/odin-gpu-pkg/qcdxkm8350.diag.sys'

d = bytearray(open(SRC, 'rb').read())
SECS = [('DxKmdAto', 0x1000, 0xcc, 0x400, 0x200), ('.text', 0x2000, 0x169c30, 0x600, 0x169e00),
        ('.rdata', 0x16c000, 0x802d4, 0x16a400, 0x80400), ('.data', 0x1ed000, 0xeb1a8, 0x1ea800, 0x26a00),
        ('.pdata', 0x2d9000, 0x6908, 0x211200, 0x6a00), ('PAGE', 0x2e0000, 0xf709c, 0x217c00, 0xf7200),
        ('PAGEDATA', 0x3d8000, 0xcec, 0x30ee00, 0xe00), ('INIT', 0x3d9000, 0x151c, 0x30fc00, 0x1600),
        ('.rsrc', 0x3db000, 0x4f8, 0x311200, 0x600), ('.reloc', 0x3dc000, 0x1290, 0x311800, 0x1400)]


def va2off(rva):
    for n, sva, vsz, roff, rsz in SECS:
        if sva <= rva < sva + max(vsz, rsz):
            return roff + (rva - sva)
    raise SystemExit('bad rva %x' % rva)


def mov_neg(rd, imm16, hw=1):
    """mov w<rd>, #~(imm16 << (16*hw))  (negative, bit31 set)"""
    return 0x12800000 | (hw << 21) | (imm16 << 5) | rd


PATCH = [
    ('B  base-load',  0x317bf0, mov_neg(19, 1)),   # orig mov w19,#-0x3fffffff
    ('E  ext-load',   0x317c18, mov_neg(19, 2)),
    ('I  irp-build',  0x2e5354, mov_neg(19, 3)),
    ('Q  iface-bad',  0x2e5688, mov_neg(8, 4)),
    ('M  alloc-fail', 0x2e56e0, 0xFFFAFFFF),       # status literal, not code
    ('C  iface-fn',   0x2e55b4, mov_neg(19, 8)),    # csel w19,w19,wzr,lt
    ('O  pep-open',   0x2e52e0, mov_neg(19, 7)),    # mov w0,#0x12da (log arg)
    ('S  success',    0x317c44, mov_neg(19, 15)),   # mov w8,#4
]

if '--no-s' in sys.argv:
    PATCH = [x for x in PATCH if not x[0].startswith('S')]

for tag, rva, new in PATCH:
    o = va2off(rva)
    old = struct.unpack_from('<I', d, o)[0]
    struct.pack_into('<I', d, o, new)
    print('%-14s rva %-8s off %-9s %08x -> %08x' % (tag, hex(rva), hex(o), old, new))

if '--minimal' in sys.argv:
    # MIN: replace DxgkDdiAddDevice with a stub: *pCtx = PDO ; return 0
    o = va2off(0x317a30)
    struct.pack_into('<III', d, o, 0xF9000020, 0x52800000, 0xD65F03C0)
    print('%-14s rva %-8s off %-9s -> str x0,[x1] ; mov w0,#0 ; ret' % ('MIN adddev', hex(0x317a30), hex(o)))

if '--startdev' in sys.argv:
    # T: DxgkDdiStartDevice (table slot right after AddDevice) returns 0xFFF4FFFF
    o = va2off(0x317d10)
    old = struct.unpack_from('<II', d, o)
    struct.pack_into('<II', d, o, mov_neg(0, 11), 0xD65F03C0)   # mov w0,#-0xB0001 ; ret
    print('%-14s rva %-8s off %-9s %08x/%08x -> mov w0,#-0xB0001 ; ret' % ('T  startdev', hex(0x317d10), hex(o), old[0], old[1]))

open(DST, 'wb').write(bytes(d))
print('wrote', DST, len(d), 'bytes')
