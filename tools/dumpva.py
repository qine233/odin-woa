#!/usr/bin/env python3
"""Translate a kernel VA inside a Windows crash dump (PAGE/DU64) and dump bytes.

Kernel/complete dumps are laid out as:
  0x0000  DUMP_HEADER64 (0x2000)
  0x2000  bitmap block header: u64 PageSize, u64 TotalPages, u64 ValidPages,
          then ceil(TotalPages/8) bytes of bits (1 = page present in dump)
  pages   the present pages, in ascending physical order, PageSize each

usage: dumpva.py <dump> <hex-va> [len] [--str]
       dumpva.py <dump> --info
"""
import struct, sys

HDR = 0x2000

class Dump:
    def __init__(self, path):
        self.f = open(path, 'rb')
        h = self.f.read(HDR)
        self.sig = h[0:4]
        self.valid = h[4:8]
        if self.sig != b'PAGE' or self.valid != b'DU64':
            raise SystemExit(f"not a PAGE/DU64 dump: {self.sig!r}/{self.valid!r}")
        self.major, self.minor = struct.unpack_from('<II', h, 8)
        self.cr3 = struct.unpack_from('<Q', h, 0x10)[0]
        self.machine = struct.unpack_from('<I', h, 0x30)[0]
        self.nproc = struct.unpack_from('<I', h, 0x34)[0]
        self.code = struct.unpack_from('<I', h, 0x38)[0]
        self.params = list(struct.unpack_from('<QQQQ', h, 0x40))
        self.file_size = self._size()

        self.f.seek(HDR)
        self.page_size, self.total_pages, self.valid_pages = struct.unpack('<QQQ', self.f.read(24))
        if self.page_size not in (0x1000, 0x10000):
            raise SystemExit(f"odd page size {self.page_size:#x}")
        nbits = (self.total_pages + 7) // 8
        self.bitmap = self.f.read(nbits)
        self.pages_off = HDR + 24 + nbits
        self.pages_off = (self.pages_off + self.page_size - 1) // self.page_size * self.page_size
        # prefix counts for PA -> offset
        self.prefix = [0] * (self.total_pages + 1)
        c = 0
        for i in range(self.total_pages):
            if self.bitmap[i >> 3] >> (i & 7) & 1:
                c += 1
            self.prefix[i + 1] = c

    def _size(self):
        import os
        return os.path.getsize(self.f.name)

    def present(self, pa):
        idx = pa // self.page_size
        if idx >= self.total_pages:
            return False
        return bool(self.bitmap[idx >> 3] >> (idx & 7) & 1)

    def read_pa(self, pa, n):
        out = bytearray()
        while n > 0:
            idx = pa // self.page_size
            if not self.present(pa):
                return None
            off = self.pages_off + self.prefix[idx] * self.page_size + (pa % self.page_size)
            self.f.seek(off)
            chunk = min(n, self.page_size - (pa % self.page_size))
            b = self.f.read(chunk)
            if len(b) != chunk:
                return None
            out += b
            pa += chunk
            n -= chunk
        return bytes(out)

    def read_va(self, va, n):
        out = bytearray()
        while n > 0:
            pa = self.translate(va)
            if pa is None:
                return None
            chunk = min(n, 0x1000 - (va & 0xFFF))
            b = self.read_pa(pa, chunk)
            if b is None:
                return None
            out += b
            va += chunk
            n -= chunk
        return bytes(out)

    def translate(self, va):
        e = self.read_pa(self.cr3 & ~0xFFF, 0x1000)
        if e is None:
            return None
        i4 = (va >> 39) & 0x1FF
        v = struct.unpack_from('<Q', e, i4 * 8)[0]
        if not v & 1:
            return None
        e = self.read_pa(v & 0x000FFFFFFFFFF000, 0x1000)
        if e is None:
            return None
        i3 = (va >> 30) & 0x1FF
        v = struct.unpack_from('<Q', e, i3 * 8)[0]
        if not v & 1:
            return None
        if v & 0x80:                                   # 1 GB page
            return (v & 0x000FFFFFC0000000) + (va & 0x3FFFFFFF)
        e = self.read_pa(v & 0x000FFFFFFFFFF000, 0x1000)
        if e is None:
            return None
        i2 = (va >> 21) & 0x1FF
        v = struct.unpack_from('<Q', e, i2 * 8)[0]
        if not v & 1:
            return None
        if v & 0x80:                                   # 2 MB page
            return (v & 0x000FFFFFFFE00000) + (va & 0x1FFFFF)
        e = self.read_pa(v & 0x000FFFFFFFFFF000, 0x1000)
        if e is None:
            return None
        i1 = (va >> 12) & 0x1FF
        v = struct.unpack_from('<Q', e, i1 * 8)[0]
        if not v & 1:
            return None
        return (v & 0x000FFFFFFFFFF000) + (va & 0xFFF)

    def ustr(self, va):
        """Read a UNICODE_STRING (x64: u16 len, u16 max, u32 pad, u64 buf)."""
        h = self.read_va(va, 16)
        if h is None:
            return None
        ln, mx = struct.unpack_from('<HH', h, 0)
        buf = struct.unpack_from('<Q', h, 8)[0]
        if ln == 0 or ln > 1000 or (ln & 1):
            return None
        s = self.read_va(buf, ln)
        if s is None:
            return None
        return s.decode('utf-16le', 'replace')


def main():
    p = sys.argv[1]
    d = Dump(p)
    if len(sys.argv) < 3 or sys.argv[2] == '--info':
        print(f"file={p} ({d.file_size/1e9:.2f} GB)")
        print(f"ver={d.major}.{d.minor} machine={d.machine:#x} nproc={d.nproc}")
        print(f"bugcheck={d.code:#x} params={[hex(x) for x in d.params]}")
        print(f"cr3={d.cr3:#x} page={d.page_size:#x} pages={d.total_pages} valid={d.valid_pages}")
        print(f"pages_off={d.pages_off:#x}")
        return
    va = int(sys.argv[2], 16)
    n = int(sys.argv[3]) if len(sys.argv) > 3 and not sys.argv[3].startswith('--') else 64
    b = d.read_va(va, n)
    if b is None:
        print(f"VA {va:#x} not present (pa={d.translate(va)})")
        return
    print(f"VA {va:#x} -> pa {d.translate(va):#x}")
    print(' '.join(f'{x:02x}' for x in b))
    if '--str' in sys.argv:
        u = d.ustr(va)
        print("UNICODE_STRING:", u if u else "(not a UNICODE_STRING)")
        return
    for enc in ('utf-16le', 'latin-1'):
        try:
            print(f"[{enc}]", b.decode(enc, 'replace'))
        except Exception:
            pass

if __name__ == '__main__':
    main()
