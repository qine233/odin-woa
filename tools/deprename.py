#!/usr/bin/env python3
"""Binary-rename a Name(_DEP) object inside a compiled ACPI table.

Why: DSDT.dsl is a *decompiled* file with no External() declarations, so
`iasl DSDT.dsl` dies with hundreds of "Object does not exist" errors and no
AML is produced.  But all we need for the dependency experiments is to make
one _DEP object stop being called "_DEP" -- the object itself may stay.  ACPI
names are fixed 4 bytes, so we can rewrite the name in place, keep the table
length, and just fix the table checksum (byte 8).

usage:
  deprename.py <in.aml> <out.aml> --list
  deprename.py <in.aml> <out.aml> --dep-contains IPCC --new-name ZDEP
"""
import sys, argparse, hashlib

NAME_OP = 0x08  # NameOp


def name_string(b, i):
    """decode an ACPI NameString at b[i]; return (string, next_index) or (None, i)."""
    start = i
    if i < len(b) and b[i] == 0x5C:      # RootChar '\'
        i += 1
    if i < len(b) and b[i] == 0x5E:      # ParentPrefixChar '^'
        return None, start
    parts = []
    nseg = 1
    if i < len(b) and b[i] == 0x2E:      # DualNamePrefix
        nseg = 2
        i += 1
    elif i < len(b) and b[i] == 0x2F:    # MultiNamePrefix
        nseg = b[i + 1]
        i += 2
    for _ in range(nseg):
        seg = b[i:i + 4]
        if len(seg) < 4 or any(c not in b'ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_' for c in seg):
            return None, start
        parts.append(seg.decode('ascii'))
        i += 4
    return '.'.join(parts), i


def find_deps(b):
    """yield (offset_of_NameOp, name, package_element_strings)"""
    for i in range(len(b) - 5):
        if b[i] == NAME_OP and b[i + 1:i + 5] == b'_DEP':
            j = i + 5
            elems = []
            if j < len(b) and b[j] == 0x12:  # PackageOp
                # PkgLength: 1..4 bytes, top two bits encode byte count
                pk = b[j + 1]
                nbytes = pk >> 6
                if nbytes == 0:
                    plen = pk & 0x3F
                    k = j + 2
                else:
                    plen = pk & 0x0F
                    for x in range(nbytes):
                        plen |= b[j + 2 + x] << (4 + 8 * x)
                    k = j + 2 + nbytes
                numelem = b[k] if k < len(b) else 0
                k += 1
                for _ in range(min(numelem, 16)):
                    s, k2 = name_string(b, k)
                    if s is None:
                        break
                    elems.append(s)
                    k = k2
                    if k < len(b) and b[k] == 0x00:  # trailing ',' encoded as ZeroOp? no: skip
                        pass
            yield i, b[i + 1:i + 5].decode(), elems


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('src')
    ap.add_argument('dst')
    ap.add_argument('--list', action='store_true')
    ap.add_argument('--dep-contains')
    ap.add_argument('--new-name', default='ZDEP')
    ap.add_argument('--all', action='store_true', help='rename every _DEP')
    a = ap.parse_args()

    b = bytearray(open(a.src, 'rb').read())
    if b[:4] != b'DSDT' and b[:4] != b'SSDT':
        sys.exit('not an ACPI table')

    hits = list(find_deps(b))
    print(f'{a.src}: {len(b)} bytes, checksum byte={b[8]:#04x}, {len(hits)} _DEP objects')
    for off, nm, elems in hits:
        mark = ''
        if a.dep_contains and any(a.dep_contains in e for e in elems):
            mark = '   <== MATCH'
        print(f'  @{off:#07x} {nm}: {elems}{mark}')

    if a.list:
        return

    todo = []
    for off, nm, elems in hits:
        if a.all:
            todo.append(off)
        elif a.dep_contains and any(a.dep_contains in e for e in elems):
            todo.append(off)
    if not todo:
        sys.exit('nothing matched')
    for off in todo:
        old = bytes(b[off + 1:off + 5])
        b[off + 1:off + 5] = a.new_name.encode()
        print(f'renamed {old.decode()} -> {a.new_name} @{off:#07x}')

    # ACPI table checksum: all bytes sum to 0 mod 256
    ln = int.from_bytes(b[4:8], 'little')
    if ln != len(b):
        print(f'WARNING: header length {ln} != file size {len(b)}')
    total = sum(b) & 0xFF
    b[8] = (b[8] - total) & 0xFF
    assert sum(b) & 0xFF == 0, 'checksum fix failed'

    open(a.dst, 'wb').write(bytes(b))
    print(f'wrote {a.dst}: {len(b)} bytes, checksum now {b[8]:#04x}')
    print('md5 in ', hashlib.md5(open(a.src, 'rb').read()).hexdigest())
    print('md5 out', hashlib.md5(bytes(b)).hexdigest())


if __name__ == '__main__':
    main()
