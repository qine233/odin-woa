#!/bin/zsh
# Round H47 raw deploy (dirty NTFS safe path): odinpep v17e (v17c + live kernel log thread to C:\woa-diag\peplog_h47.txt)
#  - SYSTEM hive raw-fixed in place (MFT record 2201, 2 clusters): EarlyAttempts 1->0 + header Seq2:=Seq1 clean + checksum
#    (stale SYSTEM.LOG1/LOG2 ignored as hive is clean; log files untouched)
#  - odinpep66.sys raw-swapped in place (MFT record 1470; exact 40912B re-signed PE)
#  - existing C:\woa-diag\h44\pwrdiag.exe / peplog.exe reused (md5 verified), outputs to h47 by Windows
#  - ESP cmd updated rw (FAT32) + fsck.fat -a; boot via fastboot set_active a + boot AUD88. No power-off.
set -o pipefail
cd ${HOME}/.gemini/antigravity/scratch/woa-odin
D=ODIN_SERIAL_PLACEHOLDER
R=out/umdtest/roundH47
H41=out/umdtest/roundH41
NEW_DRV=$R/odinpep66.v17e.40912.signed.sys
RAW_OLD_DRV=a1ba83c31f3a8bad0f1248703b394001
RAW_NEW_DRV=000a18d37a0d269c253682aa13a5b4e0
NEW_PWDIAG=834c40005cf934a8d2fdf0568b413648
NEW_PEPLOG=d4a45825875eb69e9389c0dff980a44c
NEW_CMD=158c894445197b39f5a48878580001a6
SYS_OLD=55e9a067bcd434975be13a9bed3e056c
SYS_NEW=a2446a1d69f3acb71aa2811ee84fdfd3

[ "$(md5 -q $NEW_DRV)" = "$RAW_NEW_DRV" ] || { echo ABORT_LOCAL_DRV; exit 1; }
[ "$(stat -f%z $NEW_DRV)" = "40912" ] || { echo ABORT_LOCAL_DRV_SIZE; exit 1; }
[ "$(md5 -q $H41/bin/pwrdiag.exe)" = "$NEW_PWDIAG" ] || { echo ABORT_LOCAL_PWDIAG; exit 1; }
[ "$(md5 -q $H41/bin/peplog.exe)" = "$NEW_PEPLOG" ] || { echo ABORT_LOCAL_PEPLOG; exit 1; }
[ "$(md5 -q $R/000-h47.cmd)" = "$NEW_CMD" ] || { echo ABORT_LOCAL_CMD; exit 1; }

if ! adb -s $D shell 'echo ADB_OK' 2>/dev/null | LC_ALL=C tr -d '\r' | grep -q ADB_OK; then
  echo ABORT_DEVICE_NOT_ADB; adb devices -l; exit 3
fi
[ "$(adb -s $D get-state 2>/dev/null | LC_ALL=C tr -d '\r')" = "recovery" ] || { echo ABORT_NOT_RECOVERY; exit 3; }

# 1) Read-only NTFS inspection
adb -s $D shell 'set -e
umount /mnt/win 2>/dev/null || true
umount /mnt/esp 2>/dev/null || true
mkdir -p /mnt/win /mnt/esp
mount.ntfs -o ro /dev/block/by-name/win /mnt/win
grep " /mnt/win " /proc/mounts | grep -q " ro," || { echo WIN_NOT_RO; exit 1; }
echo RO_PREP_OK' | LC_ALL=C tr -d '\r' | tail -2 || { echo ABORT_RO_PREP; exit 1; }

CHK=$(adb -s $D shell 'md5sum /mnt/win/Windows/System32/drivers/odinpep66.sys /mnt/win/woa-diag/h44/pwrdiag.exe /mnt/win/woa-diag/h44/peplog.exe /mnt/win/Windows/System32/config/SYSTEM 2>&1; test -e /mnt/win/ProgramData/topaz/umd.log.enable && echo LOG_ENABLE_PRESENT || echo LOG_ENABLE_ABSENT' | LC_ALL=C tr -d '\r')
echo "$CHK"
PEPNOW=$(echo "$CHK" | awk '$2=="/mnt/win/Windows/System32/drivers/odinpep66.sys"{print $1}')
SYS_PRENOW=$(echo "$CHK" | awk '$2=="/mnt/win/Windows/System32/config/SYSTEM"{print $1}')
[ "$PEPNOW" = "$RAW_OLD_DRV" ] || { echo "ABORT_UNEXPECTED_PEP_$PEPNOW"; exit 1; }
[ "$SYS_PRENOW" = "$SYS_OLD" ] || { echo "ABORT_UNEXPECTED_SYS_$SYS_PRENOW"; exit 1; }
[ "$(echo "$CHK" | awk '$2=="/mnt/win/woa-diag/h44/pwrdiag.exe"{print $1}')" = "$NEW_PWDIAG" ] || { echo ABORT_PWDIAG_MISMATCH; exit 1; }
[ "$(echo "$CHK" | awk '$2=="/mnt/win/woa-diag/h44/peplog.exe"{print $1}')" = "$NEW_PEPLOG" ] || { echo ABORT_PEPLOG_MISMATCH; exit 1; }
echo "$CHK" | grep -q LOG_ENABLE_PRESENT || { echo ABORT_LOG_MISSING; exit 1; }

# 2) SYSTEM hive raw fix: EarlyAttempts 1->0, Seq2:=Seq1 clean, checksum; verifies ro pull md5 == SYS_OLD and post == SYS_NEW
python3 $R/raw_fix_system_h47.py 2>&1 | tee /private/tmp/H47_SYSFIX.txt || { echo ABORT_SYSFIX; exit 1; }
grep -q SYSTEM_RAW_FIX_OK /private/tmp/H47_SYSFIX.txt || { echo ABORT_SYSFIX_VERIFY; exit 1; }
[ "$(md5 -q /private/tmp/SYSTEM.h47.patched)" = "$SYS_NEW" ] || { echo ABORT_SYS_LOCAL_MD5; exit 1; }

# 3) Raw cluster swap of odinpep66.sys (script unmounts /mnt/win first; NTFS unmounted for dd)
python3 $R/raw_patch_h47.py $NEW_DRV || { echo ABORT_RAW_PATCH; exit 1; }

# 4) Re-mount NTFS read-only to verify plain file md5 + untouched safety files
adb -s $D shell 'set -e
umount /mnt/win 2>/dev/null || true
mount.ntfs -o ro /dev/block/by-name/win /mnt/win
grep " /mnt/win " /proc/mounts | grep -q " ro," || { echo WIN_NOT_RO; exit 1; }
md5sum /mnt/win/Windows/System32/drivers/odinpep66.sys /mnt/win/Windows/System32/config/SYSTEM /mnt/win/woa-diag/h44/pwrdiag.exe /mnt/win/woa-diag/h44/peplog.exe
ls -la /mnt/win/woa-diag/h47 /mnt/win/woa-diag/peplog_h47.txt 2>&1 || true
sync; umount /mnt/win 2>/dev/null || true; sync' | LC_ALL=C tr -d '\r' | tee /tmp/H47RAW_POSTNTFS.txt || { echo ABORT_POST_CHECK; exit 1; }
grep -q "$RAW_NEW_DRV  /mnt/win/Windows/System32/drivers/odinpep66.sys" /tmp/H47RAW_POSTNTFS.txt || { echo ABORT_POST_DRV_MD5; exit 1; }
grep -q "$SYS_NEW  /mnt/win/Windows/System32/config/SYSTEM" /tmp/H47RAW_POSTNTFS.txt || { echo ABORT_POST_SYS_MD5; exit 1; }
grep -q "$NEW_PWDIAG  /mnt/win/woa-diag/h44/pwrdiag.exe" /tmp/H47RAW_POSTNTFS.txt || { echo ABORT_POST_PWDIAG; exit 1; }
grep -q "$NEW_PEPLOG  /mnt/win/woa-diag/h44/peplog.exe" /tmp/H47RAW_POSTNTFS.txt || { echo ABORT_POST_PEPLOG; exit 1; }

# 5) ESP cmd (FAT32 rw, fsck.fat -a only)
adb -s $D shell 'rm -rf /tmp/h47raw; mkdir -p /tmp/h47raw' >/dev/null
adb -s $D push $R/000-h47.cmd /tmp/h47raw/000-h47.cmd >/dev/null || { echo PUSH_FAIL_CMD; exit 1; }
adb -s $D shell 'set -e
grep -q " /mnt/esp " /proc/mounts && umount /mnt/esp 2>/dev/null || true
mount -o rw /dev/block/by-name/esp /mnt/esp
grep " /mnt/esp " /proc/mounts | grep -q " rw," || { echo ESP_NOT_RW; exit 1; }
mkdir -p /mnt/esp/OdinQueue
rm -f /mnt/esp/OdinQueue/*.cmd
cp /tmp/h47raw/000-h47.cmd /mnt/esp/OdinQueue/000-h47.cmd
sync
ls -la /mnt/esp/OdinQueue/; df -k /mnt/esp' | LC_ALL=C tr -d '\r'
G=$(adb -s $D shell 'md5sum /mnt/esp/OdinQueue/000-h47.cmd' | awk '{print $1}' | LC_ALL=C tr -d '\r')
echo "CHK cmd want=$NEW_CMD got=$G"; [ "$NEW_CMD" = "$G" ] || { echo ABORT_MD5_CMD; exit 1; }
adb -s $D shell 'sync; umount /mnt/esp 2>/dev/null || true; sync; /system/bin/fsck.fat -a /dev/block/by-name/esp >/dev/null 2>&1; sync' >/dev/null 2>&1 || true

# 6) boot Windows with UEFI AUD88 (only set_active a + boot; no flash)
adb -s $D reboot bootloader >/dev/null 2>&1 || true
for i in $(seq 1 40); do
  if fastboot devices 2>/dev/null | grep -q "$D"; then echo "FASTBOOT_READY i=$i"; break; fi
  sleep 1
done
fastboot -s $D set_active a 2>&1 | tail -1
fastboot -s $D boot out/umdtest/roundAUD99/uefi-odin-woa-AUD88.img 2>&1 | tail -4
echo "BOOT_SENT $(date +%T) (H47 raw: odinpep v17e 40912B live logger; SYSTEM rawfixed clean EA=0; h44 exes)"
sleep 15
echo "fastboot: $(fastboot devices 2>/dev/null | tr '\n' ' ')"
echo "adb: $(adb devices 2>/dev/null | awk 'NR>1 && NF>0 {print $1" "$2}' | tr '\n' ' ')"
exit 0
