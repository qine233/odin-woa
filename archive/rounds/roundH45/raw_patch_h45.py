#!/usr/bin/env python3
"""Raw-cluster swap of C:\\Windows\\System32\\drivers\\odinpep66.sys on a dirty NTFS volume.

Same sanctioned approach used in PWR4 (see odin-bringup-log §H41): the volume is
mounted read-only only; the driver's existing $DATA clusters are overwritten in
place via dd, with MFT record / metadata / file size untouched. New signed PE is
re-signed to exactly the existing real size (40912 bytes) so the Authenticode
signature stays at EOF.
"""
import os, sys, struct, hashlib, subprocess
sys.path.insert(0, '/private/tmp')
import ntfs_raw

ADB = ['adb', '-s', 'ODIN_SERIAL_PLACEHOLDER']
DEV = '/dev/block/sda35'
RECNO = 1470

def sh(cmd, timeout=300):
    return subprocess.run(ADB + ['shell', cmd], capture_output=True, timeout=timeout)

def main():
    new_path = sys.argv[1]
    dry = '--dry' in sys.argv
    new_data = open(new_path, 'rb').read()
    new_md5 = hashlib.md5(new_data).hexdigest()
    old_want = 'f4854544c0422f601c25b786223a5776'
    new_want = '6936b439f437550695ff3fbd5876f972'
    print('new', new_path, 'size', len(new_data), 'md5', new_md5)
    assert new_md5 == new_want, 'new md5 mismatch'
    st = subprocess.run(ADB + ['get-state'], capture_output=True).stdout.decode().strip()
    print('adb state:', st)
    if st != 'recovery':
        print('ERROR: device not in recovery'); return 2

    # Raw write requires no NTFS rw mount; unmount any read-only helper mount too.
    sh('umount /mnt/win 2>/dev/null; umount /mnt/win 2>/dev/null; sync')

    nt = ntfs_raw.NTFS()
    nt.summary()
    assert nt.cluster_size == 4096 and nt.record_size == 4096
    rec_lcn = nt.mft_lcn + RECNO
    raw = ntfs_raw.read_clusters(rec_lcn, 1, nt.cluster_size)
    if len(raw) != nt.record_size or raw[:4] != b'FILE':
        print('ERROR bad MFT record 1470 len', len(raw), raw[:4]); return 3
    rec = ntfs_raw.apply_fixup(raw)
    flags = struct.unpack_from('<H', rec, 0x16)[0]
    rn2 = struct.unpack_from('<I', rec, 0x2c)[0]
    names = []
    runs = []
    real = alloc = None
    has_attrlist = False
    for a in ntfs_raw.iter_attrs(rec):
        if a['type'] == 0x30:
            v = a['value']; nl = v[0x40]
            nm = v[0x42:0x42+nl*2].decode('utf-16le', 'replace')
            names.append(nm)
        elif a['type'] == 0x20:
            has_attrlist = True
        elif a['type'] == 0x80 and a['name'] == '':
            if not a['nr']:
                print('ERROR resident DATA'); return 4
            real = a['real']; alloc = a['alloc']
            buf = rec[a['off']+a['runlist_off']:a['off']+a['len']]
            runs = ntfs_raw.decode_runs(buf)
    print('rec', RECNO, 'flags', hex(flags), 'rn2', rn2, 'names', names)
    print('attrlist', has_attrlist, 'real', real, 'alloc', alloc, 'runs', runs)
    if not (flags & 1) or rn2 != RECNO:
        print('ERROR record flags/rn2'); return 5
    if not any(n.lower() == 'odinpep66.sys' for n in names):
        print('ERROR not odinpep66.sys'); return 6
    if has_attrlist or not runs or real != len(new_data):
        print('ERROR attrlist/runs/real-size mismatch'); return 7
    runs = sorted(runs)
    alloc_bytes = sum(ln for _, ln, lcn in runs if lcn is not None) * nt.cluster_size
    if alloc_bytes < len(new_data):
        print('ERROR new larger than allocation', alloc_bytes); return 8
    if any(lcn is None for _, _, lcn in runs):
        print('ERROR sparse run'); return 9

    cur = bytearray()
    for vcn, ln, lcn in runs:
        cur += ntfs_raw.read_clusters(lcn, ln, nt.cluster_size)
    cur_md5 = hashlib.md5(bytes(cur[:real])).hexdigest()
    print('current md5', cur_md5, 'expected', old_want)
    if cur_md5 != old_want:
        print('ERROR current driver md5 mismatch'); return 10
    open('/private/tmp/odinpep66.v17b.fromdisk.bin', 'wb').write(bytes(cur[:real]))
    open('/private/tmp/odinpep66.v17b.allclusters.bin', 'wb').write(bytes(cur))

    img = new_data + b'\0' * (alloc_bytes - len(new_data))
    if dry:
        print('DRY OK: would write', alloc_bytes, 'bytes to runs', runs)
        return 0
    ok = True
    for vcn, ln, lcn in runs:
        off = vcn * nt.cluster_size
        chunk = img[off:off+ln*nt.cluster_size]
        tmp = '/private/tmp/h45_drv_chunk.bin'
        open(tmp, 'wb').write(chunk)
        p = subprocess.run(ADB + ['push', tmp, '/tmp/h45_drv_chunk.bin'], capture_output=True)
        if p.returncode != 0:
            print('push failed', p.stderr.decode()); ok = False; break
        r = sh('dd if=/tmp/h45_drv_chunk.bin of=%s bs=%d seek=%d count=%d conv=notrunc 2>&1; sync; echo dd_rc=$?' % (DEV, nt.cluster_size, lcn, ln))
        print('dd lcn=%d n=%d: %s' % (lcn, ln, r.stdout.decode().strip()[-240:]))
        if r.returncode != 0 or 'dd_rc=0' not in r.stdout.decode():
            ok = False; break
    if not ok:
        print('ERROR write failed'); return 11

    # read back
    back = bytearray()
    for vcn, ln, lcn in runs:
        back += ntfs_raw.read_clusters(lcn, ln, nt.cluster_size)
    back_md5 = hashlib.md5(bytes(back[:real])).hexdigest()
    pad_ok = all(b == 0 for b in bytes(back[real:alloc_bytes]))
    print('readback md5', back_md5, 'want', new_want, 'MATCH' if back_md5 == new_want else 'MISMATCH', 'pad_zero', pad_ok)
    if back_md5 != new_want or not pad_ok:
        print('ERROR readback verification failed'); return 12
    # verify MFT record 1470 raw bytes unchanged (metadata untouched)
    raw2 = ntfs_raw.read_clusters(rec_lcn, 1, nt.cluster_size)
    if raw2 != raw:
        print('ERROR MFT record 1470 changed'); return 13
    print('RAW_SWAP_OK rec=%d lcn=%d clusters=%d real=%d old=%s new=%s' % (
        RECNO, runs[0][2], alloc_bytes // nt.cluster_size, real, old_want, new_md5))
    return 0

if __name__ == '__main__':
    sys.exit(main())
