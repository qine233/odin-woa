#!/usr/bin/env python3
"""generic PE import dumper: pimp.py <file> [dll-filter]
prints: dll!name  iat_rva  iat_slot_rva
"""
import struct, sys

path = sys.argv[1]
filt = sys.argv[2].lower() if len(sys.argv) > 2 else None
d = open(path, 'rb').read()
pe = struct.unpack_from('<I', d, 0x3c)[0]
nsec = struct.unpack_from('<H', d, pe + 6)[0]
optsz = struct.unpack_from('<H', d, pe + 20)[0]
opt = pe + 24
magic = struct.unpack_from('<H', d, opt)[0]
dd = opt + (112 if magic == 0x20b else 96)
imp_rva, imp_sz = struct.unpack_from('<II', d, dd + 8)
secs = []
so = opt + optsz
for i in range(nsec):
    o = so + i * 40
    name = d[o:o + 8].rstrip(b'\0').decode('latin1')
    vsz, va, rsz, roff = struct.unpack_from('<IIII', d, o + 8)
    secs.append((name, va, vsz, roff, rsz))


def r2o(rva):
    for name, sva, vsz, roff, rsz in secs:
        if sva <= rva < sva + max(vsz, rsz):
            return roff + (rva - sva)
    return None


def cstr(o):
    e = d.index(b'\0', o)
    return d[o:e].decode('latin1')


o = r2o(imp_rva)
while True:
    ilt, ts, fc, nameRva, first = struct.unpack_from('<IIIII', d, o)
    if nameRva == 0:
        break
    dll = cstr(r2o(nameRva))
    if filt is None or filt in dll.lower():
        t = r2o(ilt or first)
        idx = 0
        while True:
            v = struct.unpack_from('<Q', d, t + idx * 8)[0]
            if v == 0:
                break
            if v & (1 << 63):
                nm = 'ord#%d' % (v & 0xffff)
            else:
                nm = cstr(r2o((v & 0x7fffffff) + 2))
            print('%s!%s  iat=%#x  slot=%d' % (dll, nm, first + idx * 8, idx))
            idx += 1
    o += 20
