#!/usr/bin/env python3
"""map an RVA to its aarch64 .pdata function range (+ enclosing export name if any).

usage: pefn.py <file> <rva_hex>
"""
import sys, struct

path = sys.argv[1]
want = int(sys.argv[2], 16)
d = open(path, 'rb').read()
pe = struct.unpack_from('<I', d, 0x3c)[0]
nsec = struct.unpack_from('<H', d, pe + 6)[0]
optsz = struct.unpack_from('<H', d, pe + 20)[0]
base = pe + 24 + optsz
secs = []
for i in range(nsec):
    o = base + 40 * i
    name = d[o:o + 8].rstrip(b'\0').decode('latin1')
    vsz, va, rsz, roff = struct.unpack_from('<IIII', d, o + 8)
    secs.append((name, va, vsz, roff, rsz))

def sec(name):
    for s in secs:
        if s[0] == name:
            return s
    return None

def rva2off(va):
    for n, sva, vsz, roff, rsz in secs:
        if sva <= va < sva + max(vsz, rsz) and roff:
            return roff + (va - sva)
    return None

# .pdata
pd = sec('.pdata')
funcs = []
if pd:
    n, sva, vsz, roff, rsz = pd
    for o in range(roff, roff + rsz, 8):
        b, u = struct.unpack_from('<II', d, o)
        if b == 0 or b == 0xFFFFFFFF:
            continue
        # ARM64 packed/unpacked: function length is not stored; use next entry's begin
        funcs.append(b)
funcs = sorted(set(funcs))
start = None
nxt = None
for i, b in enumerate(funcs):
    if b <= want:
        start = b
        nxt = funcs[i + 1] if i + 1 < len(funcs) else None
    else:
        break
print('func start %08x  next %s  offset +0x%x' % (start, ('%08x' % nxt) if nxt else '?', want - start))

# exports
ed = sec('.edata')
if ed:
    n, sva, vsz, roff, rsz = ed
    o = roff
    (ch, ts, maj, mn, nameRva, ordBase, nfun, nnam, afun, anam, aord) = struct.unpack_from('<IIHHIIIIIII', d, o)
    named = []
    for i in range(nnam):
        no = rva2off(anam + 4 * i)
        nrva = struct.unpack_from('<I', d, no)[0]
        oo = rva2off(aord + 2 * i)
        ordi = struct.unpack_from('<H', d, oo)[0]
        fo = rva2off(afun + 4 * ordi)
        frva = struct.unpack_from('<I', d, fo)[0]
        nmo = rva2off(nrva)
        nm = d[nmo:d.index(b'\0', nmo)].decode('latin1')
        named.append((frva, nm))
    named.sort()
    for frva, nm in named:
        if frva <= want < frva + 0x4000 and frva <= start + 0x4000:
            pass
    prev = None
    for frva, nm in named:
        if frva <= start:
            prev = (frva, nm)
        else:
            break
    print('nearest export: %s' % (prev,))
