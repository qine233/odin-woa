#!/bin/zsh
# Round H45 deploy: odinpep v17c (IRQL-safe legal PoFx PEP plugin + discrete processor perf states)
# + pwrdiag/peplog + mandatory SYSTEM fix + boot. Does NOT change UMD/KMD/VSS. No power-off.
set -o pipefail
cd ${HOME}/.gemini/antigravity/scratch/woa-odin
D=ODIN_SERIAL_PLACEHOLDER
R=out/umdtest/roundH45
H41=out/umdtest/roundH41
V17B_PEP=f4854544c0422f601c25b786223a5776
V17C_PEP=a84883ba8e0e09493185c0b9931ec700
V17A_PEP=bef162c94df2f521a418914681bad991
NEW_PWDIAG=834c40005cf934a8d2fdf0568b413648
NEW_PEPLOG=d4a45825875eb69e9389c0dff980a44c
NEW_CMD=49646dc75dfd7162ca71497c584d9635

# local sanity
[ "$(md5 -q $R/odinpep66.v17c.signed.sys)" = "$V17C_PEP" ] || { echo ABORT_LOCAL_PEP; exit 1; }
[ "$(md5 -q $H41/bin/pwrdiag.exe)" = "$NEW_PWDIAG" ] || { echo ABORT_LOCAL_PWDIAG; exit 1; }
[ "$(md5 -q $H41/bin/peplog.exe)" = "$NEW_PEPLOG" ] || { echo ABORT_LOCAL_PEPLOG; exit 1; }
[ "$(md5 -q $R/000-h45.cmd)" = "$NEW_CMD" ] || { echo ABORT_LOCAL_CMD; exit 1; }

if ! adb -s $D shell 'echo ADB_OK' 2>/dev/null | LC_ALL=C tr -d '\r' | grep -q ADB_OK; then
  echo ABORT_DEVICE_NOT_ADB; adb devices -l; exit 3
fi

adb -s $D shell "set -e
mkdir -p /mnt/esp /mnt/win
grep -q ' /mnt/esp ' /proc/mounts || mount /dev/block/by-name/esp /mnt/esp
grep ' /mnt/esp ' /proc/mounts | grep -q ' rw' || { umount /mnt/esp 2>/dev/null || true; mount -o rw /dev/block/by-name/esp /mnt/esp; }
grep ' /mnt/win ' /proc/mounts | grep -q ' rw' || { umount /mnt/win 2>/dev/null || true; mount.ntfs -o rw /dev/block/by-name/win /mnt/win; }
grep ' /mnt/win ' /proc/mounts | grep -q ' rw' || { echo WIN_NOT_RW; exit 1; }
grep ' /mnt/esp ' /proc/mounts | grep -q ' rw' || { echo ESP_NOT_RW; exit 1; }
echo PREP_OK" | LC_ALL=C tr -d '\r' | tail -2 || { echo ABORT_PREP; exit 1; }

CHK=$(adb -s $D shell 'md5sum /mnt/win/Windows/System32/drivers/odinpep66.sys /mnt/win/woa-diag/kmd_prev/odinpep66.v17a.sys.bak /mnt/win/woa-diag/kmd_prev/odinpep66.v16.sys.bak /mnt/win/ProgramData/topaz/umd.log.enable 2>&1' | LC_ALL=C tr -d '\r')
echo "$CHK"
DPEP=$(echo "$CHK" | awk '$2=="/mnt/win/Windows/System32/drivers/odinpep66.sys"{print $1}')
V17AB=$(echo "$CHK" | awk '$2=="/mnt/win/woa-diag/kmd_prev/odinpep66.v17a.sys.bak"{print $1}')
[ "$DPEP" = "$V17B_PEP" ] || { echo "ABORT_UNEXPECTED_PEP_$DPEP"; exit 1; }
if [ -n "$V17AB" ] && [ "$V17AB" != "$V17A_PEP" ]; then echo "ABORT_V17A_BAK_MISMATCH_$V17AB"; exit 1; fi
echo "DEVICE_BEFORE PEP=$DPEP V17ABAK=${V17AB:-absent}"

# push payloads
adb -s $D shell 'rm -rf /tmp/h45; mkdir -p /tmp/h45' >/dev/null
adb -s $D push "$R/odinpep66.v17c.signed.sys" /tmp/h45/odinpep66.sys >/dev/null || { echo PUSH_FAIL_PEP; exit 1; }
adb -s $D push "$H41/bin/pwrdiag.exe" /tmp/h45/pwrdiag.exe >/dev/null || { echo PUSH_FAIL_PWDIAG; exit 1; }
adb -s $D push "$H41/bin/peplog.exe" /tmp/h45/peplog.exe >/dev/null || { echo PUSH_FAIL_PEPLOG; exit 1; }
adb -s $D push "$R/000-h45.cmd" /tmp/h45/000-h45.cmd >/dev/null || { echo PUSH_FAIL_CMD; exit 1; }

adb -s $D shell "set -e
mkdir -p /mnt/win/woa-diag/kmd_prev /mnt/win/woa-diag/h45 /mnt/win/Windows/System32/drivers
if [ ! -f /mnt/win/woa-diag/kmd_prev/odinpep66.v17b.sys.bak ]; then cp /mnt/win/Windows/System32/drivers/odinpep66.sys /mnt/win/woa-diag/kmd_prev/odinpep66.v17b.sys.bak; fi
cp /tmp/h45/odinpep66.sys /mnt/win/Windows/System32/drivers/odinpep66.sys
cp /tmp/h45/pwrdiag.exe /mnt/win/woa-diag/h45/pwrdiag.exe
cp /tmp/h45/peplog.exe /mnt/win/woa-diag/h45/peplog.exe
rm -f /mnt/win/woa-diag/h45/*.txt
sync
md5sum /mnt/win/Windows/System32/drivers/odinpep66.sys /mnt/win/woa-diag/h45/pwrdiag.exe /mnt/win/woa-diag/h45/peplog.exe /mnt/win/woa-diag/kmd_prev/odinpep66.v17a.sys.bak /mnt/win/woa-diag/kmd_prev/odinpep66.v17b.sys.bak" | LC_ALL=C tr -d '\r' > /tmp/H45_CHK.txt
cat /tmp/H45_CHK.txt
g() { awk -v p="$1" '$2==p{print $1}' /tmp/H45_CHK.txt; }
[ "$(g /mnt/win/Windows/System32/drivers/odinpep66.sys)" = "$V17C_PEP" ] || { echo ABORT_MD5_PEP; exit 1; }
[ "$(g /mnt/win/woa-diag/h45/pwrdiag.exe)" = "$NEW_PWDIAG" ] || { echo ABORT_MD5_PWDIAG; exit 1; }
[ "$(g /mnt/win/woa-diag/h45/peplog.exe)" = "$NEW_PEPLOG" ] || { echo ABORT_MD5_PEPLOG; exit 1; }
[ "$(g /mnt/win/woa-diag/kmd_prev/odinpep66.v17a.sys.bak)" = "$V17A_PEP" ] || { echo ABORT_MD5_V17ABAK; exit 1; }
[ "$(g /mnt/win/woa-diag/kmd_prev/odinpep66.v17b.sys.bak)" = "$V17B_PEP" ] || { echo ABORT_MD5_V17BBAK; exit 1; }

# ESP cmd
adb -s $D shell "set -e
mkdir -p /mnt/esp/OdinQueue
rm -f /mnt/esp/OdinQueue/*.cmd
cp /tmp/h45/000-h45.cmd /mnt/esp/OdinQueue/000-h45.cmd
sync
ls -la /mnt/esp/OdinQueue/; df -k /mnt/esp" | LC_ALL=C tr -d '\r'
W=$(md5 -q $R/000-h45.cmd); G=$(adb -s $D shell 'md5sum /mnt/esp/OdinQueue/000-h45.cmd' | awk '{print $1}' | LC_ALL=C tr -d '\r')
echo "CHK cmd want=$W got=$G"; [ "$W" = "$G" ] || { echo ABORT_MD5_CMD; exit 1; }

# SYSTEM hive fix (mandatory every boot)
adb -s $D pull /mnt/win/Windows/System32/config/SYSTEM /private/tmp/SYSTEM.h45pre >/dev/null || { echo PULL_SYSTEM_FAIL; exit 1; }
cp -f /private/tmp/SYSTEM.h45pre /private/tmp/SYSTEM.h45fixed
python3 /private/tmp/fix_system_aud88.py /private/tmp/SYSTEM.h45fixed || { echo ABORT_SYSTEM_FIX; exit 1; }
echo "FIXEDCHK: $(/opt/homebrew/bin/hivexget /private/tmp/SYSTEM.h45fixed 'ControlSet001\Services\Q2qA660Pnp\Parameters' | grep -E 'EarlyAttempts|RebootAtSec' | tr '\n' ' ')"
/opt/homebrew/bin/hivexget /private/tmp/SYSTEM.h45fixed 'ControlSet001\Services\Q2qA660Pnp\Parameters' | grep -q '"EarlyAttempts"=dword:00000000' || { echo ABORT_EARLY_NOT_ZERO; exit 1; }
/opt/homebrew/bin/hivexget /private/tmp/SYSTEM.h45fixed 'ControlSet001\Services\Q2qA660Pnp\Parameters' | grep -q '"RebootAtSec"=dword:00000000' || { echo ABORT_REBOOTAT_NOT_ZERO; exit 1; }
FSYSMD=$(md5 -q /private/tmp/SYSTEM.h45fixed)
echo "FIXED_SYSTEM_MD5=$FSYSMD"
adb -s $D push /private/tmp/SYSTEM.h45fixed /tmp/SYSTEM.h45fixed >/dev/null || { echo PUSH_SYSTEM_FAIL; exit 1; }
adb -s $D shell "set -e
cp /tmp/SYSTEM.h45fixed /mnt/win/Windows/System32/config/SYSTEM
rm -f /mnt/win/Windows/System32/config/SYSTEM.LOG1 /mnt/win/Windows/System32/config/SYSTEM.LOG2
sync
md5sum /mnt/win/Windows/System32/config/SYSTEM" | LC_ALL=C tr -d '\r' > /tmp/SYS45_PUSH_CHK.txt
cat /tmp/SYS45_PUSH_CHK.txt
DSYSMD=$(tail -1 /tmp/SYS45_PUSH_CHK.txt | awk '{print $1}')
[ "$DSYSMD" = "$FSYSMD" ] || { echo ABORT_SYSTEM_MD5_MISMATCH; exit 1; }

L=$(adb -s $D shell 'test -e /mnt/win/ProgramData/topaz/umd.log.enable && echo PRESENT || echo ABSENT' | LC_ALL=C tr -d '\r')
echo "CHK umd.log.enable=$L"; [ "$L" = "PRESENT" ] || { echo ABORT_LOG_MISSING; exit 1; }

adb -s $D shell 'sync; umount /mnt/win 2>/dev/null || true; sync; umount /mnt/esp 2>/dev/null || true; sync; /system/bin/fsck.fat -a /dev/block/by-name/esp >/dev/null 2>&1; sync' >/dev/null 2>&1 || true
adb -s $D reboot bootloader >/dev/null 2>&1 || true
for i in $(seq 1 40); do
  if fastboot devices 2>/dev/null | grep -q "$D"; then echo "FASTBOOT_READY i=$i"; break; fi
  sleep 1
done
fastboot -s $D set_active a 2>&1 | tail -1
fastboot -s $D boot out/umdtest/roundAUD99/uefi-odin-woa-AUD88.img 2>&1 | tail -4
echo "BOOT_SENT $(date +%T) (H45: odinpep v17c IRQL-safe PEP plugin perf states; pwrdiag+peplog; EarlyAttempts=0)"
sleep 15
echo "fastboot: $(fastboot devices 2>/dev/null | tr '\n' ' ')"
echo "adb: $(adb devices 2>/dev/null | awk 'NR>1 && NF>0 {print $1" "$2}' | tr '\n' ' ')"
exit 0
