#!/bin/zsh
# Round H45 raw deploy (dirty NTFS safe path): odinpep v17c (IRQL-safe PoFx PEP plugin + discrete perf states)
# TWRP ntfs-3g 2022.5.17 refuses rw mount of unclean volume ("Metadata kept in Windows cache"), so:
#  - SYSTEM hive is pulled read-only and verified (all mandatory safety values already 0/4/1; no write needed, LOG1/2 left for Windows)
#  - odinpep66.sys is swapped in place at raw cluster level (MFT/metadata untouched; exact 40912B re-signed PE)
#  - existing C:\woa-diag\h44\pwrdiag.exe / peplog.exe are reused (md5 verified), outputs go to h45 by Windows
#  - ESP cmd updated rw (FAT32) + fsck.fat -a; boot via fastboot set_active a + boot AUD88. No power-off.
set -o pipefail
cd ${HOME}/.gemini/antigravity/scratch/woa-odin
D=ODIN_SERIAL_PLACEHOLDER
R=out/umdtest/roundH45
H41=out/umdtest/roundH41
NEW_DRV=$R/odinpep66.v17c.40912.signed.sys
RAW_OLD=f4854544c0422f601c25b786223a5776
RAW_NEW=6936b439f437550695ff3fbd5876f972
NEW_PWDIAG=834c40005cf934a8d2fdf0568b413648
NEW_PEPLOG=d4a45825875eb69e9389c0dff980a44c
NEW_CMD=338e8e2fc1fb8727f0246a6c75bd3c52

[ "$(md5 -q $NEW_DRV)" = "$RAW_NEW" ] || { echo ABORT_LOCAL_DRV; exit 1; }
[ "$(stat -f%z $NEW_DRV)" = "40912" ] || { echo ABORT_LOCAL_DRV_SIZE; exit 1; }
[ "$(md5 -q $H41/bin/pwrdiag.exe)" = "$NEW_PWDIAG" ] || { echo ABORT_LOCAL_PWDIAG; exit 1; }
[ "$(md5 -q $H41/bin/peplog.exe)" = "$NEW_PEPLOG" ] || { echo ABORT_LOCAL_PEPLOG; exit 1; }
[ "$(md5 -q $R/000-h45.cmd)" = "$NEW_CMD" ] || { echo ABORT_LOCAL_CMD; exit 1; }

if ! adb -s $D shell 'echo ADB_OK' 2>/dev/null | LC_ALL=C tr -d '\r' | grep -q ADB_OK; then
  echo ABORT_DEVICE_NOT_ADB; adb devices -l; exit 3
fi
[ "$(adb -s $D get-state 2>/dev/null | LC_ALL=C tr -d '\r')" = "recovery" ] || { echo ABORT_NOT_RECOVERY; exit 3; }

# 1) Read-only NTFS inspection + SYSTEM pull/verification
adb -s $D shell 'set -e
umount /mnt/win 2>/dev/null || true
umount /mnt/esp 2>/dev/null || true
mkdir -p /mnt/win /mnt/esp
mount.ntfs -o ro /dev/block/by-name/win /mnt/win
grep " /mnt/win " /proc/mounts | grep -q " ro," || { echo WIN_NOT_RO; exit 1; }
echo RO_PREP_OK' | LC_ALL=C tr -d '\r' | tail -2 || { echo ABORT_RO_PREP; exit 1; }

CHK=$(adb -s $D shell 'md5sum /mnt/win/Windows/System32/drivers/odinpep66.sys /mnt/win/woa-diag/h44/pwrdiag.exe /mnt/win/woa-diag/h44/peplog.exe 2>&1; test -e /mnt/win/ProgramData/topaz/umd.log.enable && echo LOG_ENABLE_PRESENT || echo LOG_ENABLE_ABSENT' | LC_ALL=C tr -d '\r')
echo "$CHK"
PEPNOW=$(echo "$CHK" | awk '$2=="/mnt/win/Windows/System32/drivers/odinpep66.sys"{print $1}')
[ "$PEPNOW" = "$RAW_OLD" ] || { echo "ABORT_UNEXPECTED_PEP_$PEPNOW"; exit 1; }
[ "$(echo "$CHK" | awk '$2=="/mnt/win/woa-diag/h44/pwrdiag.exe"{print $1}')" = "$NEW_PWDIAG" ] || { echo ABORT_PWDIAG_MISMATCH; exit 1; }
[ "$(echo "$CHK" | awk '$2=="/mnt/win/woa-diag/h44/peplog.exe"{print $1}')" = "$NEW_PEPLOG" ] || { echo ABORT_PEPLOG_MISMATCH; exit 1; }
echo "$CHK" | grep -q LOG_ENABLE_PRESENT || { echo ABORT_LOG_MISSING; exit 1; }

adb -s $D pull /mnt/win/Windows/System32/config/SYSTEM /private/tmp/SYSTEM.h45rawpre >/dev/null || { echo PULL_SYSTEM_FAIL; exit 1; }
SYSMD=$(md5 -q /private/tmp/SYSTEM.h45rawpre)
echo "SYSTEM_PULL_MD5=$SYSMD"
python3 - <<'PY' || { echo ABORT_SYSTEM_CHECK; exit 1; }
import sys
sys.path.insert(0, '/private/tmp')
from regf_locate import Regf
r = Regf('/private/tmp/SYSTEM.h45rawpre')
def dw(path, name):
    vs = r.values(r.get_key(path))
    v = vs[name]
    return int.from_bytes(v['data'], 'little')
def chk(path, name, want):
    got = dw(path, name)
    print('CHK', path.split('\\')[-1], name, got)
    assert got == want, (path, name, got, want)
chk(r'ControlSet001\Services\Q2qA660Pnp\Parameters', 'EarlyAttempts', 0)
chk(r'ControlSet001\Services\Q2qA660Pnp\Parameters', 'RebootAtSec', 0)
for svc in ['wuauserv','UsoSvc','WaaSMedicSvc','DoSvc','BITS','TrustedInstaller']:
    chk('ControlSet001\\Services\\' + svc, 'Start', 4)
for p in [r'ControlSet001\Enum\ACPI\QCOM1A1B\1',
          r'ControlSet001\Enum\ADSA\VEN_QCOM&DEV_1A22&SUBSYS_MTP08350\3&3064a92&0&0',
          r'ControlSet001\Enum\ADCM\VEN_QCOM&DEV_1AC1&SUBSYS_MTP08350\4&2e3a314d&0&0']:
    chk(p, 'ConfigFlags', 1)
chk(r'ControlSet001\Enum\ACPI\QCOM1A1B\1', 'EarlyAttempts', 0)
chk(r'ControlSet001\Enum\ACPI\QCOM1A1B\1', 'RebootAtSec', 0)
print('SYSTEM_SAFE_OK (no write needed; LOG1/2 preserved for Windows replay)')
PY

adb -s $D shell 'sync; umount /mnt/win 2>/dev/null || true; sync' >/dev/null 2>&1 || true

# 2) Raw cluster swap of odinpep66.sys (NTFS unmounted)
python3 $R/raw_patch_h45.py $NEW_DRV || { echo ABORT_RAW_PATCH; exit 1; }

# 3) Re-mount NTFS read-only to verify plain file md5 + untouched safety files
adb -s $D shell 'set -e
mount.ntfs -o ro /dev/block/by-name/win /mnt/win
grep " /mnt/win " /proc/mounts | grep -q " ro," || { echo WIN_NOT_RO; exit 1; }
md5sum /mnt/win/Windows/System32/drivers/odinpep66.sys /mnt/win/woa-diag/h44/pwrdiag.exe /mnt/win/woa-diag/h44/peplog.exe
ls -la /mnt/win/woa-diag/h45 2>&1 || true
sync; umount /mnt/win 2>/dev/null || true; sync' | LC_ALL=C tr -d '\r' | tee /tmp/H45RAW_POSTNTFS.txt || { echo ABORT_POST_CHECK; exit 1; }
grep -q "$RAW_NEW  /mnt/win/Windows/System32/drivers/odinpep66.sys" /tmp/H45RAW_POSTNTFS.txt || { echo ABORT_POST_DRV_MD5; exit 1; }
grep -q "$NEW_PWDIAG  /mnt/win/woa-diag/h44/pwrdiag.exe" /tmp/H45RAW_POSTNTFS.txt || { echo ABORT_POST_PWDIAG; exit 1; }
grep -q "$NEW_PEPLOG  /mnt/win/woa-diag/h44/peplog.exe" /tmp/H45RAW_POSTNTFS.txt || { echo ABORT_POST_PEPLOG; exit 1; }

# 4) ESP cmd (FAT32 rw, fsck.fat -a only)
adb -s $D shell 'rm -rf /tmp/h45raw; mkdir -p /tmp/h45raw' >/dev/null
adb -s $D push $R/000-h45.cmd /tmp/h45raw/000-h45.cmd >/dev/null || { echo PUSH_FAIL_CMD; exit 1; }
adb -s $D shell 'set -e
grep -q " /mnt/esp " /proc/mounts && umount /mnt/esp 2>/dev/null || true
mount -o rw /dev/block/by-name/esp /mnt/esp
grep " /mnt/esp " /proc/mounts | grep -q " rw," || { echo ESP_NOT_RW; exit 1; }
mkdir -p /mnt/esp/OdinQueue
rm -f /mnt/esp/OdinQueue/*.cmd
cp /tmp/h45raw/000-h45.cmd /mnt/esp/OdinQueue/000-h45.cmd
sync
ls -la /mnt/esp/OdinQueue/; df -k /mnt/esp' | LC_ALL=C tr -d '\r'
G=$(adb -s $D shell 'md5sum /mnt/esp/OdinQueue/000-h45.cmd' | awk '{print $1}' | LC_ALL=C tr -d '\r')
echo "CHK cmd want=$NEW_CMD got=$G"; [ "$NEW_CMD" = "$G" ] || { echo ABORT_MD5_CMD; exit 1; }
adb -s $D shell 'sync; umount /mnt/esp 2>/dev/null || true; sync; /system/bin/fsck.fat -a /dev/block/by-name/esp >/dev/null 2>&1; sync' >/dev/null 2>&1 || true

# 5) boot Windows with UEFI AUD88 (only set_active a + boot; no flash)
adb -s $D reboot bootloader >/dev/null 2>&1 || true
for i in $(seq 1 40); do
  if fastboot devices 2>/dev/null | grep -q "$D"; then echo "FASTBOOT_READY i=$i"; break; fi
  sleep 1
done
fastboot -s $D set_active a 2>&1 | tail -1
fastboot -s $D boot out/umdtest/roundAUD99/uefi-odin-woa-AUD88.img 2>&1 | tail -4
echo "BOOT_SENT $(date +%T) (H45 raw: odinpep v17c 40912B IRQL-safe PEP plugin; h44 exes; SYSTEM safe already)"
sleep 15
echo "fastboot: $(fastboot devices 2>/dev/null | tr '\n' ' ')"
echo "adb: $(adb devices 2>/dev/null | awk 'NR>1 && NF>0 {print $1" "$2}' | tr '\n' ' ')"
exit 0
