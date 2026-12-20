#!/usr/bin/env python3
import struct, sys

class Regf:
    def __init__(self, path):
        self.b = bytearray(open(path, 'rb').read())
        assert self.b[:4] == b'regf', 'not regf'
        self.root = struct.unpack_from('<I', self.b, 0x24)[0]
        self.base = 4096

    def off(self, cell):
        return self.base + cell

    def cell_data(self, cell):
        o = self.off(cell)
        sz = struct.unpack_from('<i', self.b, o)[0]
        if sz >= 0:
            raise ValueError('cell not allocated %x' % cell)
        return o + 4, -sz - 4

    def nk_name(self, cell):
        o, ln = self.cell_data(cell)
        sig = self.b[o:o+2]
        if sig != b'nk':
            raise ValueError('not nk at %x: %r' % (cell, bytes(sig)))
        flags = struct.unpack_from('<H', self.b, o+2)[0]
        n = struct.unpack_from('<H', self.b, o+0x48)[0]
        raw = bytes(self.b[o+0x4c:o+0x4c+n])
        if flags & 0x20:
            return raw.decode('latin1')
        return raw.decode('utf-16le', errors='replace')

    def subkeys(self, cell):
        o, ln = self.cell_data(cell)
        num = struct.unpack_from('<I', self.b, o+0x14)[0]
        sl = struct.unpack_from('<I', self.b, o+0x1c)[0]
        if num == 0 or sl == 0 or sl == 0xffffffff:
            return []
        return self._parse_list(sl, num)

    def _parse_list(self, cell, num):
        res = []
        o, ln = self.cell_data(cell)
        sig = bytes(self.b[o:o+2])
        n = struct.unpack_from('<H', self.b, o+2)[0]
        if sig in (b'lf', b'lh'):
            for i in range(n):
                e = o + 4 + i*8
                res.append(struct.unpack_from('<I', self.b, e)[0])
            return res
        if sig == b'li':
            for i in range(n):
                e = o + 4 + i*4
                res.append(struct.unpack_from('<I', self.b, e)[0])
            return res
        if sig == b'ri':
            for i in range(n):
                e = o + 4 + i*4
                sub = struct.unpack_from('<I', self.b, e)[0]
                res.extend(self._parse_list(sub, 0))
            return res
        raise ValueError('unknown list sig %r at %x' % (sig, cell))

    def get_key(self, path):
        cell = self.root
        if not path:
            return cell
        for part in path.split('\\'):
            if not part: continue
            found = None
            for sk in self.subkeys(cell):
                if self.nk_name(sk).lower() == part.lower():
                    found = sk; break
            if found is None:
                raise KeyError('missing key %s (at %s)' % (part, path))
            cell = found
        return cell

    def values(self, kcell):
        o, ln = self.cell_data(kcell)
        num = struct.unpack_from('<I', self.b, o+0x24)[0]
        vl = struct.unpack_from('<I', self.b, o+0x28)[0]
        res = {}
        if num == 0 or vl == 0 or vl == 0xffffffff:
            return res
        vo, vln = self.cell_data(vl)
        for i in range(num):
            vk = struct.unpack_from('<I', self.b, vo + i*4)[0]
            vko, vklen = self.cell_data(vk)
            assert bytes(self.b[vko:vko+2]) == b'vk', hex(vk)
            nlen = struct.unpack_from('<H', self.b, vko+2)[0]
            dlen = struct.unpack_from('<I', self.b, vko+4)[0]
            doff = struct.unpack_from('<I', self.b, vko+8)[0]
            dtype = struct.unpack_from('<I', self.b, vko+0xc)[0]
            flags = struct.unpack_from('<H', self.b, vko+0x10)[0]
            raw = bytes(self.b[vko+0x14:vko+0x14+nlen])
            name = raw.decode('latin1') if (flags & 1) else raw.decode('utf-16le', errors='replace')
            if dlen & 0x80000000:
                size = dlen & 0x7fffffff
                data_file_off = vko + 8
                data = bytes(self.b[vko+8:vko+8+size])
                inline = True
            else:
                size = dlen
                data_file_off = None
                data = b''
                inline = False
                if size:
                    dob, dsz = self.cell_data(doff)
                    data_file_off = dob
                    data = bytes(self.b[dob:dob+size])
            res[name] = dict(vk_cell=vk, vk_file_off=self.off(vk), vko=vko, dtype=dtype,
                             size=size, inline=inline, data=data, data_file_off=data_file_off)
        return res

    def dump(self, path):
        k = self.get_key(path)
        print('KEY', path, 'nk cell', hex(k), 'file_off', hex(self.off(k)))
        for n, v in self.values(k).items():
            d = v['data']
            if v['dtype'] == 4 and len(d) >= 4:
                dv = str(struct.unpack_from('<I', d, 0)[0])
            elif v['dtype'] == 1:
                dv = repr(d[:60])
            else:
                dv = d[:24].hex()
            print('  %-24s type=%-3d size=%-3d %-6s data_file_off=%s  %s' % (
                n, v['dtype'], v['size'], 'inline' if v['inline'] else 'cell',
                hex(v['data_file_off']) if v['data_file_off'] is not None else '-', dv))

if __name__ == '__main__':
    r = Regf(sys.argv[1])
    for p in sys.argv[2:]:
        r.dump(p)
