#!/usr/bin/env python3
"""Minimal NTFS raw reader via adb dd (4Kn-aware) for locating a file's extents."""
import struct, subprocess, sys, os, hashlib, time

DEV = '/dev/block/sda35'
ADB = ['adb', '-s', 'ODIN_SERIAL_PLACEHOLDER']

def adb_shell(cmd, timeout=600):
    return subprocess.run(ADB + ['shell', cmd], capture_output=True, timeout=timeout)

def read_clusters(lcn, nclusters, cluster_size, out_path=None):
    """Read clusters raw from device via exec-out dd, write to out_path or return bytes."""
    if nclusters <= 0:
        return b''
    cmd = "dd if=%s bs=%d skip=%d count=%d 2>/dev/null" % (DEV, cluster_size, lcn, nclusters)
    p = subprocess.Popen(ADB + ['exec-out', cmd], stdout=subprocess.PIPE)
    if out_path is None:
        data = p.stdout.read()
        p.wait()
        return data
    with open(out_path, 'wb') as f:
        while True:
            chunk = p.stdout.read(4*1024*1024)
            if not chunk: break
            f.write(chunk)
    p.wait()
    return None

def apply_fixup(rec):
    b = bytearray(rec)
    if len(b) < 512 or b[:4] != b'FILE':
        return b
    usa_off, usa_cnt = struct.unpack_from('<HH', b, 4)
    if usa_cnt < 2 or usa_off + usa_cnt*2 > len(b):
        return b
    stride = len(b) // (usa_cnt - 1)
    usn = bytes(b[usa_off:usa_off+2])
    for i in range(1, usa_cnt):
        end = i*stride - 2
        if bytes(b[end:end+2]) != usn:
            pass  # still apply usa value
        b[end:end+2] = b[usa_off+2*i:usa_off+2*i+2]
    return b

def iter_attrs(rec):
    first = struct.unpack_from('<H', rec, 0x14)[0]
    o = first
    n = len(rec)
    while o + 4 <= n:
        t = struct.unpack_from('<I', rec, o)[0]
        if t == 0xffffffff or t == 0:
            break
        ln = struct.unpack_from('<I', rec, o+4)[0]
        if ln < 8 or o + ln > n:
            break
        nr = rec[o+8]
        name_len = rec[o+9]
        name_off = struct.unpack_from('<H', rec, o+0xA)[0]
        name = ''
        if name_len and name_off + name_len*2 <= ln:
            name = bytes(rec[o+name_off:o+name_off+name_len*2]).decode('utf-16le', errors='replace')
        a = dict(type=t, len=ln, nr=nr, name=name, off=o)
        if nr:
            a['start_vcn'], a['last_vcn'] = struct.unpack_from('<QQ', rec, o+0x10)
            a['runlist_off'], a['comp_unit'] = struct.unpack_from('<HH', rec, o+0x20)
            a['alloc'], a['real'], a['init'] = struct.unpack_from('<QQQ', rec, o+0x28)
        else:
            vlen = struct.unpack_from('<I', rec, o+0x10)[0]
            voff = struct.unpack_from('<H', rec, o+0x14)[0]
            a['vlen'] = vlen
            a['voff'] = voff
            a['value'] = bytes(rec[o+voff:o+voff+vlen])
        yield a
        o += ln

def decode_runs(buf):
    runs = []
    i = 0; lcn = 0; vcn = 0
    while i < len(buf):
        h = buf[i]; i += 1
        if h == 0: break
        lsz = h & 0xf; osz = h >> 4
        if lsz == 0 or i + lsz + osz > len(buf):
            break
        length = int.from_bytes(buf[i:i+lsz], 'little', signed=False); i += lsz
        if osz == 0:
            runs.append((vcn, length, None))
            sparse = True
        else:
            delta = int.from_bytes(buf[i:i+osz], 'little', signed=True); i += osz
            lcn += delta
            runs.append((vcn, length, lcn))
        vcn += length
    return runs

class NTFS:
    def __init__(self):
        bs = read_clusters(0, 1, 512)  # first 512 bytes boot sector
        self.raw_boot = bs
        self.bps = struct.unpack_from('<H', bs, 0x0b)[0]
        self.spc = bs[0x0d]
        self.cluster_size = self.bps * self.spc
        self.total_sectors = struct.unpack_from('<Q', bs, 0x28)[0]
        self.mft_lcn = struct.unpack_from('<Q', bs, 0x30)[0]
        self.mftmirr_lcn = struct.unpack_from('<Q', bs, 0x38)[0]
        cpmft = struct.unpack_from('<b', bs, 0x40)[0]
        cpib = struct.unpack_from('<b', bs, 0x44)[0]
        self.record_size = (self.cluster_size * cpmft) if cpmft > 0 else (1 << (-cpmft))
        self.index_rec_size = (self.cluster_size * cpib) if cpib > 0 else (1 << (-cpib))
        # read MFT record 0 (may be record_size bytes, spanning clusters)
        ncl = (self.record_size + self.cluster_size - 1) // self.cluster_size
        r0 = read_clusters(self.mft_lcn, ncl, self.cluster_size)[:self.record_size]
        r0 = apply_fixup(r0)
        self.mft_record0 = r0
        self.mft_runs = None
        self.mft_size = None
        for a in iter_attrs(r0):
            if a['type'] == 0x80 and a['name'] == '':
                data = r0[a['off']+a['runlist_off']: a['off']+a['len']]
                self.mft_runs = decode_runs(data)
                self.mft_size = a['real']
        # attribute list extending $MFT (rare)
        self.mft_ext_runs = []

    def summary(self):
        print('bps=%d spc=%d cluster=%d total_sectors=%d mft_lcn=%d mftmirr_lcn=%d record=%d idxrec=%d mft_size=%d' % (
            self.bps, self.spc, self.cluster_size, self.total_sectors, self.mft_lcn, self.mftmirr_lcn,
            self.record_size, self.index_rec_size, self.mft_size))
        print('mft runs:', self.mft_runs)

def load_mft(ntfs, path='/private/tmp/mft.bin', force=False):
    if os.path.exists(path) and not force and os.path.getsize(path) == ntfs.mft_size:
        return
    t0 = time.time()
    with open(path, 'wb') as f:
        f.truncate(ntfs.mft_size)
    for vcn, length, lcn in ntfs.mft_runs:
        if lcn is None:
            continue
        off = vcn * ntfs.cluster_size
        # read in chunks of up to 128MB
        CH = 32768  # clusters of 4096 = 128MB
        done = 0
        with open(path, 'r+b') as f:
            while done < length:
                n = min(CH, length - done)
                cmd = "dd if=%s bs=%d skip=%d count=%d 2>/dev/null" % (DEV, ntfs.cluster_size, lcn+done, n)
                p = subprocess.Popen(ADB + ['exec-out', cmd], stdout=subprocess.PIPE)
                f.seek(off + done*ntfs.cluster_size)
                got = 0
                while True:
                    b = p.stdout.read(4*1024*1024)
                    if not b: break
                    f.write(b); got += len(b)
                p.wait()
                exp = n*ntfs.cluster_size
                print('  read run lcn=%d n=%d got=%d/%d (%.1fs)' % (lcn+done, n, got, exp, time.time()-t0), flush=True)
                if got != exp:
                    raise RuntimeError('short read lcn=%d got %d want %d' % (lcn+done, got, exp))
                done += n

def scan_names(path, record_size, wanted=None):
    """Return dict name -> list of info for in-use records."""
    res = []
    sz = os.path.getsize(path)
    n = sz // record_size
    with open(path, 'rb') as f:
        for i in range(n):
            f.seek(i*record_size)
            raw = f.read(record_size)
            if len(raw) < record_size or raw[:4] != b'FILE':
                continue
            rec = apply_fixup(raw)
            flags = struct.unpack_from('<H', rec, 0x16)[0]
            if not (flags & 1):
                continue
            recno = i
            # NTFS 3.1 record number field
            rn2 = struct.unpack_from('<I', rec, 0x2c)[0]
            if rn2 != 0:
                recno = rn2
            names = []
            for a in iter_attrs(rec):
                if a['type'] == 0x30:
                    v = a['value']
                    parent = struct.unpack_from('<Q', v, 0)[0] & 0x0000ffffffffffff
                    fl = struct.unpack_from('<I', v, 0x38)[0]
                    nl = v[0x40]
                    nm = v[0x42:0x42+nl*2].decode('utf-16le', errors='replace')
                    names.append((nm, parent, fl))
            if not names:
                continue
            if wanted is not None:
                if not any(nm.lower() in wanted for nm, _, _ in names):
                    continue
            res.append(dict(recno=recno, index=i, flags=flags, names=names,
                            file=os.path.join(str(i)), raw=None))
    return res

def get_file_runs(ntfs, mft_path, target_recno):
    """Return list of (vcn, len, lcn) for unnamed $DATA of record, including attribute list records."""
    rs = ntfs.record_size
    with open(mft_path, 'rb') as f:
        f.seek(target_recno * rs)
        raw = f.read(rs)
    rec = apply_fixup(raw)
    runs = []
    exts = []
    for a in iter_attrs(rec):
        if a['type'] == 0x20:
            # attribute list: entries 26+ name
            v = a['value']; i = 0
            while i + 26 <= len(v):
                t = struct.unpack_from('<I', v, i)[0]
                rl = v[i+6]; nl = v[i+7]; noff = struct.unpack_from('<H', v, i+8)[0]
                svcn = struct.unpack_from('<Q', v, i+0x10)[0]
                mftref = struct.unpack_from('<Q', v, i+0x20)[0] & 0xffffffffffff
                nm = v[i+noff:i+noff+nl*2].decode('utf-16le', errors='replace') if nl else ''
                print('  attrlist entry type=%x name=%r start_vcn=%d mftref=%d' % (t, nm, svcn, mftref))
                if t == 0x80 and nm == '':
                    exts.append((mftref, svcn))
                i += 26 + nl*2
        if a['type'] == 0x80 and a['name'] == '' and a['nr']:
            data = rec[a['off']+a['runlist_off']: a['off']+a['len']]
            rr = decode_runs(data)
            print('  data attr in rec: start_vcn=%d last_vcn=%d real=%d runs=%d' % (a['start_vcn'], a['last_vcn'], a['real'], len(rr)))
            runs += rr
    for mftref, svcn in exts:
        with open(mft_path, 'rb') as f:
            f.seek(mftref * rs)
            raw = f.read(rs)
        rec2 = apply_fixup(raw)
        for a in iter_attrs(rec2):
            if a['type'] == 0x80 and a['name'] == '' and a['nr'] and a['start_vcn'] == svcn:
                data = rec2[a['off']+a['runlist_off']: a['off']+a['len']]
                rr = decode_runs(data)
                print('  ext rec %d: start_vcn=%d runs=%d' % (mftref, svcn, len(rr)))
                runs += rr
    runs.sort()
    return runs

if __name__ == '__main__':
    cmd = sys.argv[1]
    if cmd == 'info':
        n = NTFS(); n.summary()
    elif cmd == 'pullmft':
        n = NTFS(); n.summary(); load_mft(n, force=True)
        print('mft pulled size', os.path.getsize('/private/tmp/mft.bin'))
    elif cmd == 'find':
        n = NTFS()
        # load local mft.bin using already-known size? require pullmft first; need record_size
        rs = n.record_size
        print('record_size', rs)
        want = set(x.lower() for x in sys.argv[2:])
        hits = scan_names('/private/tmp/mft.bin', rs, want if want else None)
        for h in hits:
            print(h['index'], h['recno'], 'flags', h['flags'], h['names'])
    elif cmd == 'runs':
        n = NTFS()
        recno = int(sys.argv[2])
        runs = get_file_runs(n, '/private/tmp/mft.bin', recno)
        print('runs:', len(runs), 'total clusters:', sum(l for _, l, _ in runs))
        for r in runs[:40]:
            print(' ', r)
        import json
        json.dump(runs, open('/private/tmp/runs_%d.json' % recno, 'w'))
