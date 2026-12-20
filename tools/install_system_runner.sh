#!/usr/bin/env bash
# install_system_runner.sh - offline: make C:\OdinStage.cmd run as LocalSystem.
#
# Why this replaces the Winlogon\Userinit hook:
#   * Userinit runs with the logged-on user's token, so every privileged call
#     (pnputil, bcdedit, reg add HKLM) depends on UAC being off AND on the OOBE
#     account being an administrator.  Two assumptions, both unverifiable until
#     we are already inside Windows.
#   * A driver install launched from the interactive session can put up the
#     "Windows can't verify the publisher" dialog - and on a phone with no
#     working touchscreen that dialog is a dead end.
#   * SCM services run in session 0, i.e. with **no interactive desktop**.  A UI
#     prompt is impossible there: SetupAPI either succeeds or fails silently.
#
# The SCM-kills-us-after-30s problem is sidestepped by launching the worker through
# `start "" /b`: SCM only holds a handle to the outer cmd.exe, which exits
# immediately; the detached child is not in any job object and keeps running as
# System.
set -euo pipefail
cd "$(dirname "$0")/.."

SER=${ANDROID_SERIAL:?set ANDROID_SERIAL}
W=/mnt/win
SYS="$W/Windows/System32/config/SYSTEM"
SW="$W/Windows/System32/config/SOFTWARE"
STAMP=$(date +%Y%m%d-%H%M%S)
K='ControlSet001\Services\OdinStage'

say() { printf '\n== %s\n' "$*"; }

say "[0/7] preflight: volume must be writable (clean shutdown)"
adb -s $SER get-state
adb -s $SER shell "umount $W 2>/dev/null; umount -l $W 2>/dev/null; sleep 1; mkdir -p $W
  mount.ntfs /dev/block/by-name/win $W 2>&1 | head -3
  grep ' /mnt/win ' /proc/mounts"
adb -s $SER shell "grep ' /mnt/win ' /proc/mounts | grep -q ' rw,' || { echo '!! DIRTY/VOLUME NOT WRITABLE'; exit 1; }"

say "[1/7] backup both hives"
mkdir -p backup
adb -s $SER pull "$SYS" "backup/SYSTEM.pre-sysrunner-$STAMP.hive"  | tail -1
adb -s $SER pull "$SW"  "backup/SOFTWARE.pre-sysrunner-$STAMP.hive"| tail -1
cp "backup/SYSTEM.pre-sysrunner-$STAMP.hive"   /tmp/SYSTEM.sysrunner.hive
cp "backup/SOFTWARE.pre-sysrunner-$STAMP.hive" /tmp/SOFTWARE.sysrunner.hive

say "[2/7] SYSTEM: create service OdinStage (LocalSystem, boot-start)"
"$PWD/tools/hiveset" /tmp/SYSTEM.sysrunner.hive delkey "$K" 2>/dev/null || true
"$PWD/tools/hiveset" /tmp/SYSTEM.sysrunner.hive mkdir "$K"
"$PWD/tools/hiveset" /tmp/SYSTEM.sysrunner.hive set-sz    "$K" DisplayName  "Odin Stage"
"$PWD/tools/hiveset" /tmp/SYSTEM.sysrunner.hive set-dword "$K" Type         0x10
"$PWD/tools/hiveset" /tmp/SYSTEM.sysrunner.hive set-dword "$K" Start        2
"$PWD/tools/hiveset" /tmp/SYSTEM.sysrunner.hive set-dword "$K" ErrorControl 1
"$PWD/tools/hiveset" /tmp/SYSTEM.sysrunner.hive set-sz    "$K" ObjectName   'LocalSystem'
"$PWD/tools/hiveset" /tmp/SYSTEM.sysrunner.hive set-sz    "$K" ImagePath    'C:\Windows\System32\cmd.exe /c start "" /b C:\OdinStage.cmd'
"$PWD/tools/hiveset" /tmp/SYSTEM.sysrunner.hive ls "$K"

say "[3/7] SOFTWARE: drop the Userinit hook (restore stock value)"
"$PWD/tools/hiveset" /tmp/SOFTWARE.sysrunner.hive set-sz \
  'Microsoft\Windows NT\CurrentVersion\Winlogon' Userinit 'C:\Windows\system32\userinit.exe,'
printf 'cd Microsoft\\Windows NT\\CurrentVersion\\Winlogon\nlsval\nquit\n' \
  | hivexsh /tmp/SOFTWARE.sysrunner.hive 2>&1 | grep -i userinit

say "[4/7] push hives"
adb -s $SER push /tmp/SYSTEM.sysrunner.hive   "$SYS" | tail -1
adb -s $SER push /tmp/SOFTWARE.sysrunner.hive "$SW"  | tail -1
adb -s $SER shell "sync; md5sum $SYS $SW"
echo "   local SYSTEM  : $(md5 -q /tmp/SYSTEM.sysrunner.hive)"
echo "   local SOFTWARE: $(md5 -q /tmp/SOFTWARE.sysrunner.hive)"

say "[5/7] worker script must exist on the volume"
[ -f payload/OdinStage.cmd ] || { echo "!! payload/OdinStage.cmd missing"; exit 1; }
adb -s $SER push payload/OdinStage.cmd "$W/OdinStage.cmd" | tail -1
adb -s $SER push payload/OdinWatchdog.cmd "$W/OdinWatchdog.cmd" | tail -1
adb -s $SER shell "ls -l $W/OdinStage.cmd $W/OdinWatchdog.cmd $W/OdinWatchdog.min"

say "[6/7] verify by re-reading the pushed hives"
adb -s $SER pull "$SYS" /tmp/SYSTEM.sysrunner.verify | tail -1
printf 'cd ControlSet001\\Services\\OdinStage\nlsval\nquit\n' \
  | hivexsh /tmp/SYSTEM.sysrunner.verify 2>&1

say "[7/7] unmount"
adb -s $SER shell "sync; umount $W; sleep 1; grep ' /mnt/win ' /proc/mounts || echo UNMOUNTED"
echo SYS_RUNNER_DONE
