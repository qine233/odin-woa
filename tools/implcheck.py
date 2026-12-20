#!/usr/bin/env python3
"""implcheck.py - verify every imported (dll, symbol) of an ARM64 PE resolves.

Why: our freestanding exes are linked against .def import libs we hand-write, so
putting a function in the wrong .def produces an import that only fails on the
device (loader hard-error dialog: process alive, not one line of code executed,
no crash event). This checks the real system DLLs pulled from the device.

  usage: tools/implcheck.py <exe> <dir-with-system-dlls>
"""
import struct, sys, os

def sections(d):
    e = struct.unpack_from('<I', d, 0x3c)[0]
    assert d[e:e+4] == b'PE\0\0', "not a PE"
    coff = e + 4
    nsec = struct.unpack_from('<H', d, coff + 2)[0]
    opthsz = struct.unpack_from('<H', d, coff + 16)[0]
    opt = coff + 20
    magic = struct.unpack_from('<H', d, opt)[0]
    dd = opt + (112 if magic == 0x20b else 96)
    secs = []
    s = opt + opthsz
    for i in range(nsec):
        o = s + i * 40
        vsz, vrva, rsz, rptr = struct.unpack_from('<IIII', d, o + 8)
        secs.append((vrva, max(vsz, rsz), rptr))
    return dd, secs

def r2o(secs, rva):
    for vrva, sz, rptr in secs:
        if vrva <= rva < vrva + sz:
            return rptr + (rva - vrva)
    return None

def exports(path):
    d = open(path, 'rb').read()
    dd, secs = sections(d)
    edir_rva = struct.unpack_from('<I', d, dd)[0]
    eo = r2o(secs, edir_rva)
    if not eo:
        return set()
    nnames = struct.unpack_from('<I', d, eo + 24)[0]
    no = r2o(secs, struct.unpack_from('<I', d, eo + 32)[0])
    out = set()
    for i in range(nnames):
        o = r2o(secs, struct.unpack_from('<I', d, no + i * 4)[0])
        out.add(d[o:d.index(b'\0', o)].decode(errors='replace'))
    return out

def imports(path):
    d = open(path, 'rb').read()
    dd, secs = sections(d)
    dir_rva, dir_sz = struct.unpack_from('<II', d, dd + 8)   # import directory = entry 1
    o = r2o(secs, dir_rva)
    result = {}
    while o and o + 20 <= len(d):
        ilt, ts, fc, name_rva, iat = struct.unpack_from('<IIIII', d, o)
        if name_rva == 0 and iat == 0 and ilt == 0:
            break
        no = r2o(secs, name_rva)
        dll = d[no:d.index(b'\0', no)].decode(errors='replace') if no else '?'
        syms = []
        t = r2o(secs, iat if False else ilt) or r2o(secs, iat)
        while t:
            thunk = struct.unpack_from('<Q', d, t)[0]
            if thunk == 0:
                break
            if not (thunk >> 63):        # by name
                hn = r2o(secs, (thunk & 0x7fffffff) + 2)
                syms.append(d[hn:d.index(b'\0', hn)].decode(errors='replace'))
            else:
                syms.append("#ord%d" % (thunk & 0xffff))
            t += 8
        result[dll] = syms
        o += 20
    return result

def main():
    exe, sysdir = sys.argv[1], sys.argv[2]
    imps = imports(exe)
    bad = 0
    for dll, syms in sorted(imps.items()):
        p = os.path.join(sysdir, dll.lower())
        if not os.path.exists(p):
            p2 = os.path.join(sysdir, dll)
            p = p2 if os.path.exists(p2) else None
        if not p:
            print(f"{dll}: MISSING from {sysdir} (cannot verify {len(syms)} symbols)")
            bad += len(syms)
            continue
        ex = exports(p)
        bads = [s for s in syms if s not in ex]
        print(f"{dll}: {len(syms)} imports, {len(bads)} unresolved")
        for s in bads:
            print(f"   !! {dll}!{s} DOES NOT EXIST")
        bad += len(bads)
    print("OK - every import resolves" if bad == 0 else f"FAIL - {bad} unresolved import(s)")
    return 0 if bad == 0 else 1

if __name__ == '__main__':
    sys.exit(main())
