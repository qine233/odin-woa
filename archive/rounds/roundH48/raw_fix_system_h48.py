#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Round H48: raw-cluster patch of on-disk SYSTEM hive (dirty NTFS safe path).

Changes:
  1) Q2qA660Pnp\\Parameters\\EarlyAttempts (if nonzero) -> 0 (inline DWORD in vk cell)
  2) Base block Seq2 := Seq1 so the hive is marked clean; recompute
     base-block header checksum (XOR of first 127 dwords). Stale LOG1/LOG2 are
     then ignored by Windows instead of replaying logged dirty pages from the crashed boot.

Only the two 4096B clusters containing the modified bytes are rewritten in
place via raw dd on /dev/block/sda35; MFT record 2201 and all metadata are
untouched. No fsck.ntfs / ntfsfix; no rw mount.
"""
import os, sys, struct, hashlib, subprocess

sys.path.insert(0, '/private/tmp')
from regf_locate import Regf
import ntfs_raw

ADB = ['adb', '-s', 'ODIN_SERIAL_PLACEHOLDER']
DEV = '/dev/block/sda35'
PRE = '/private/tmp/SYSTEM.h48.pre'
NEW = '/private/tmp/SYSTEM.h48.patched'
VER = '/private/tmp/SYSTEM.h48.post'
EXPECT_PRE_MD5 = 'ae6e89691766b31a6029472cedfc1702'
SYSTEM_RECNO = 2201

def sh(cmd, timeout=300):
    return subprocess.run(ADB + ['shell', cmd], capture_output=True, timeout=timeout)

def run(cmd, timeout=300):
    return subprocess.run(cmd, capture_output=True, timeout=timeout)

def main():
    dry = '--dry' in sys.argv
    st = run(ADB + ['get-state']).stdout.decode().strip()
    print('adb state:', st)
    if st != 'recovery':
        print('ERROR: device not in recovery'); return 2

    # 1) Fresh read-only pull of current SYSTEM
    sh('umount /mnt/win 2>/dev/null; umount /mnt/win 2>/dev/null; sync')
    r = sh('mkdir -p /mnt/win; mount.ntfs -o ro %s /mnt/win; grep " /mnt/win " /proc/mounts' % DEV)
    mnt = r.stdout.decode('utf-8', 'replace')
    print('mount:', mnt.strip())
    if ' /mnt/win ' not in mnt or ' ro,' not in mnt:
        print('ERROR: ro mount failed'); return 3
    if os.path.exists(PRE): os.remove(PRE)
    p = run(ADB + ['pull', '/mnt/win/Windows/System32/config/SYSTEM', PRE])
    print(p.stdout.decode('utf-8', 'replace').strip())
    if p.returncode != 0 or not os.path.exists(PRE):
        print('ERROR: pull SYSTEM failed', p.stderr.decode('utf-8', 'replace')); return 4
    old_sys = open(PRE, 'rb').read()
    md5_old = hashlib.md5(old_sys).hexdigest()
    print('pulled SYSTEM md5', md5_old, 'size', len(old_sys))
    if md5_old != EXPECT_PRE_MD5:
        print('ERROR: unexpected SYSTEM md5 (want %s)' % EXPECT_PRE_MD5); return 5

    # Unmount before raw dd operations
    sh('sync; umount /mnt/win 2>/dev/null || true; sync')

    # 2) Parse hive, verify safety values, compute edits
    reg = Regf(PRE)
    if reg.b[:4] != b'regf':
        print('ERROR: not regf'); return 6
    seq1 = struct.unpack_from('<I', reg.b, 4)[0]
    seq2 = struct.unpack_from('<I', reg.b, 8)[0]
    csum_stored = struct.unpack_from('<I', reg.b, 0x1fc)[0]
    csum_calc = 0
    for i in range(0, 0x1fc, 4):
        csum_calc ^= struct.unpack_from('<I', reg.b, i)[0]
    print('header seq1=0x%x seq2=0x%x dirty=%s csum=0x%x calc=0x%x' % (
        seq1, seq2, seq1 != seq2, csum_stored, csum_calc))
    if csum_stored != csum_calc:
        print('ERROR: pre-patch header checksum mismatch'); return 7

    def getdw(path, name):
        vals = reg.values(reg.get_key(path))
        v = vals[name]
        if v['dtype'] != 4 or v['size'] != 4 or v['data_file_off'] is None:
            raise ValueError('unexpected layout %s %s %r' % (path, name, v))
        return struct.unpack_from('<I', reg.b, v['data_file_off'])[0], v['data_file_off']

    # Verify mandatory safety values (must already be safe)
    for svc in ['wuauserv', 'UsoSvc', 'WaaSMedicSvc', 'DoSvc', 'BITS', 'TrustedInstaller']:
        cur, off = getdw('ControlSet001\\Services\\' + svc, 'Start')
        print('CHK Start %-16s = %d off=0x%x' % (svc, cur, off))
        if cur != 4:
            print('ERROR: service Start not 4:', svc, cur); return 8
    for pth, nm, want in [
        (r'ControlSet001\Enum\ACPI\QCOM1A1B\1', 'ConfigFlags', 1),
        (r'ControlSet001\Enum\ACPI\QCOM1A1B\1', 'EarlyAttempts', 0),
        (r'ControlSet001\Enum\ACPI\QCOM1A1B\1', 'RebootAtSec', 0),
        (r'ControlSet001\Enum\ADSA\VEN_QCOM&DEV_1A22&SUBSYS_MTP08350\3&3064a92&0&0', 'ConfigFlags', 1),
        (r'ControlSet001\Enum\ADCM\VEN_QCOM&DEV_1AC1&SUBSYS_MTP08350\4&2e3a314d&0&0', 'ConfigFlags', 1),
    ]:
        cur, off = getdw(pth, nm)
        print('CHK %s %s = %d off=0x%x' % (pth.split('\\')[-2] + '\\' + pth.split('\\')[-1], nm, cur, off))
        if cur != want:
            print('ERROR: safety value mismatch', pth, nm, cur, want); return 9

    mods = []
    # EarlyAttempts / RebootAtSec under any ControlSet*\Services\Q2qA660Pnp\Parameters
    for sk in reg.subkeys(reg.root):
        nm = reg.nk_name(sk)
        if not nm.lower().startswith('controlset'):
            continue
        try:
            base = nm + r'\Services\Q2qA660Pnp\Parameters'
            k = reg.get_key(base)
        except KeyError:
            continue
        vals = reg.values(k)
        for vn in ('EarlyAttempts', 'RebootAtSec'):
            if vn not in vals:
                continue
            v = vals[vn]
            if v['dtype'] != 4 or v['size'] != 4 or v['data_file_off'] is None:
                print('ERROR: unexpected layout', base, vn); return 10
            cur = struct.unpack_from('<I', reg.b, v['data_file_off'])[0]
            print('FOUND %s\\%s cur=%d off=0x%x inline=%s' % (base, vn, cur, v['data_file_off'], v['inline']))
            if vn == 'EarlyAttempts' and cur != 0:
                mods.append((v['data_file_off'], struct.pack('<I', 0), '%s EarlyAttempts %d->0' % (base, cur)))
            if vn == 'RebootAtSec' and cur != 0:
                mods.append((v['data_file_off'], struct.pack('<I', 0), '%s RebootAtSec %d->0' % (base, cur)))

    # Mark clean: Seq2 := Seq1, recompute checksum
    if seq1 != seq2:
        mods.append((8, struct.pack('<I', seq1), 'header Seq2 0x%x->0x%x (clean)' % (seq2, seq1)))
    if not mods:
        print('No edits needed (unexpected); aborting'); return 11

    for off, nb, desc in mods:
        reg.b[off:off + len(nb)] = nb
    if seq1 != seq2 or True:
        c = 0
        for i in range(0, 0x1fc, 4):
            c ^= struct.unpack_from('<I', reg.b, i)[0]
        old_c = bytes(reg.b[0x1fc:0x200])
        new_c = struct.pack('<I', c)
        if old_c != new_c:
            mods.append((0x1fc, new_c, 'header checksum 0x%x->0x%x' % (struct.unpack('<I', old_c)[0], c)))
            reg.b[0x1fc:0x200] = new_c
    new_sys = bytes(reg.b)
    open(NEW, 'wb').write(new_sys)
    md5_new = hashlib.md5(new_sys).hexdigest()
    print('new SYSTEM md5', md5_new, 'mods:', [m[2] for m in mods])

    diff_offs = [i for i in range(len(old_sys)) if old_sys[i] != new_sys[i]]
    print('diff bytes count', len(diff_offs), 'offsets', [hex(x) for x in diff_offs])
    allowed = set(list(range(8, 12)) + list(range(0x1fc, 0x200)) + list(range(0x1cd1084, 0x1cd1088)))
    bad = [x for x in diff_offs if x not in allowed]
    if bad:
        print('ERROR: unexpected diff offsets', [hex(x) for x in bad[:20]]); return 12

    # Verify patched hive parses cleanly
    rg2 = Regf(NEW)
    s1 = struct.unpack_from('<I', rg2.b, 4)[0]
    s2 = struct.unpack_from('<I', rg2.b, 8)[0]
    cst = struct.unpack_from('<I', rg2.b, 0x1fc)[0]
    cc = 0
    for i in range(0, 0x1fc, 4):
        cc ^= struct.unpack_from('<I', rg2.b, i)[0]
    vals = rg2.values(rg2.get_key(r'ControlSet001\Services\Q2qA660Pnp\Parameters'))
    ea = struct.unpack_from('<I', rg2.b, vals['EarlyAttempts']['data_file_off'])[0]
    ra = struct.unpack_from('<I', rg2.b, vals['RebootAtSec']['data_file_off'])[0]
    print('patched parse: seq1=0x%x seq2=0x%x clean=%s csum_ok=%s EA=%d RA=%d' % (
        s1, s2, s1 == s2, cst == cc, ea, ra))
    if s1 != s2 or cst != cc or ea != 0 or ra != 0:
        print('ERROR: patched hive verification failed'); return 13

    if dry:
        print('DRY OK (not writing)')
        return 0

    # 3) Fresh raw read of MFT record 2201 to get SYSTEM $DATA runs
    nt = ntfs_raw.NTFS()
    nt.summary()
    if not (nt.cluster_size == 4096 and nt.record_size == 4096):
        print('ERROR: unexpected geometry'); return 14
    rec_lcn = nt.mft_lcn + SYSTEM_RECNO
    raw = ntfs_raw.read_clusters(rec_lcn, 1, nt.cluster_size)
    if len(raw) != 4096 or raw[:4] != b'FILE':
        print('ERROR: bad MFT record 2201 read len=%d sig=%r' % (len(raw), raw[:4])); return 15
    rec = ntfs_raw.apply_fixup(raw)
    flags = struct.unpack_from('<H', rec, 0x16)[0]
    rn2 = struct.unpack_from('<I', rec, 0x2c)[0]
    names = []
    runs = []
    has_attrlist = False
    real = alloc = None
    for a in ntfs_raw.iter_attrs(rec):
        if a['type'] == 0x30:
            v = a['value']; nl = v[0x40]
            names.append(v[0x42:0x42 + nl * 2].decode('utf-16le', 'replace'))
        elif a['type'] == 0x20:
            has_attrlist = True
        elif a['type'] == 0x80 and a['name'] == '':
            if not a['nr']:
                print('ERROR: resident DATA'); return 16
            real = a['real']; alloc = a['alloc']
            buf = rec[a['off'] + a['runlist_off']:a['off'] + a['len']]
            runs += ntfs_raw.decode_runs(buf)
    print('MFT 2201 flags=0x%x rn2=%d names=%s attrlist=%s real=%d alloc=%d runs=%s' % (
        flags, rn2, names, has_attrlist, real, alloc, runs))
    if not (flags & 1) or rn2 != SYSTEM_RECNO:
        print('ERROR: record flags/rn2'); return 17
    if not any(n.lower() == 'system' for n in names):
        print('ERROR: record 2201 is not SYSTEM'); return 18
    if has_attrlist or not runs or real != len(old_sys):
        print('ERROR: attrlist/runs/real mismatch'); return 19
    if any(lcn is None for _, _, lcn in runs):
        print('ERROR: sparse run'); return 20
    runs.sort()

    # Verify raw file image matches pulled image exactly
    cur = bytearray()
    for vcn, ln, lcn in runs:
        cur += ntfs_raw.read_clusters(lcn, ln, nt.cluster_size)
    if bytes(cur[:real]) != old_sys:
        print('ERROR: raw device SYSTEM does not match pulled file'); return 21
    print('raw device SYSTEM matches pull md5', md5_old)

    def vcn_to_lcn(vcn):
        for rv, rl, rlcn in runs:
            if rv <= vcn < rv + rl:
                return rlcn + (vcn - rv)
        raise KeyError(vcn)

    cluster = 4096
    dirty_vcns = sorted(set(off // cluster for off in diff_offs))
    print('dirty vcns:', [hex(v) for v in dirty_vcns])
    for vcn in dirty_vcns:
        lcn = vcn_to_lcn(vcn)
        new_c = new_sys[vcn * cluster:(vcn + 1) * cluster]
        old_c = old_sys[vcn * cluster:(vcn + 1) * cluster]
        diffs = [i for i in range(cluster) if new_c[i] != old_c[i]]
        print('vcn=0x%x lcn=%d cluster_diffs=%s' % (vcn, lcn, [hex(x) for x in diffs]))
        rawc = ntfs_raw.read_clusters(lcn, 1, cluster)
        if rawc != old_c:
            print('ERROR: raw cluster at lcn %d mismatch' % lcn); return 22
        tmp = '/private/tmp/h48_sys_c_%x.bin' % vcn
        open(tmp, 'wb').write(new_c)
        run(ADB + ['shell', 'rm -f /tmp/h48_sys_c.bin'])
        p = run(ADB + ['push', tmp, '/tmp/h48_sys_c.bin'])
        if p.returncode != 0:
            print('ERROR push cluster', p.stderr.decode('utf-8', 'replace')); return 23
        r = sh('dd if=/tmp/h48_sys_c.bin of=%s bs=%d seek=%d count=1 conv=notrunc 2>&1; sync; echo dd_rc=$?' % (
            DEV, cluster, lcn), timeout=120)
        out = r.stdout.decode('utf-8', 'replace').strip()
        print('  dd:', out[-200:])
        if 'dd_rc=0' not in out:
            print('ERROR dd failed'); return 24
        back = ntfs_raw.read_clusters(lcn, 1, cluster)
        if back != new_c:
            print('ERROR readback mismatch lcn', lcn); return 25
        print('  readback OK md5', hashlib.md5(back).hexdigest())

    # Verify MFT record raw unchanged
    raw2 = ntfs_raw.read_clusters(rec_lcn, 1, nt.cluster_size)
    if raw2 != raw:
        print('ERROR: MFT record 2201 changed'); return 26
    print('MFT record 2201 raw unchanged OK')

    # 4) Remount ro, pull SYSTEM, verify patched content
    sh('umount /mnt/win 2>/dev/null; umount /mnt/win 2>/dev/null')
    r = sh('mount.ntfs -o ro %s /mnt/win; grep " /mnt/win " /proc/mounts' % DEV)
    print('remount:', r.stdout.decode('utf-8', 'replace').strip())
    if os.path.exists(VER): os.remove(VER)
    p = run(ADB + ['pull', '/mnt/win/Windows/System32/config/SYSTEM', VER])
    if p.returncode != 0 or not os.path.exists(VER):
        print('ERROR: verify pull failed'); return 27
    m = hashlib.md5(open(VER, 'rb').read()).hexdigest()
    print('verify pulled md5', m, 'expect', md5_new, 'MATCH' if m == md5_new else 'MISMATCH')
    if m != md5_new:
        print('ERROR: pulled SYSTEM md5 mismatch'); return 28
    rv = Regf(VER)
    vs1 = struct.unpack_from('<I', rv.b, 4)[0]
    vs2 = struct.unpack_from('<I', rv.b, 8)[0]
    vea = struct.unpack_from('<I', rv.b, rv.values(rv.get_key(r'ControlSet001\Services\Q2qA660Pnp\Parameters'))['EarlyAttempts']['data_file_off'])[0]
    vra = struct.unpack_from('<I', rv.b, rv.values(rv.get_key(r'ControlSet001\Services\Q2qA660Pnp\Parameters'))['RebootAtSec']['data_file_off'])[0]
    print('VERIFY seq1=0x%x seq2=0x%x clean=%s EarlyAttempts=%d RebootAtSec=%d' % (
        vs1, vs2, vs1 == vs2, vea, vra))
    if vs1 != vs2 or vea != 0 or vra != 0:
        print('ERROR: post verify failed'); return 29
    print('SYSTEM_RAW_FIX_OK old=%s new=%s' % (md5_old, md5_new))
    return 0

if __name__ == '__main__':
    sys.exit(main())
