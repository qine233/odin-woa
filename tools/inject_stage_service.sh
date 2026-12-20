#!/usr/bin/env bash
# inject_stage_service.sh - offline: drop C:\OdinStage.cmd and register the
# "OdinStage" service (Auto-start, LocalSystem) into the phone's Windows volume.
#
# Must be run while the phone is in recovery and /mnt/win is NOT mounted by
# anyone else (Windows must be off).
#
#   * backs up the SYSTEM hive to the host before touching it
#   * edits a local copy with tools/hiveset, then pushes it back
#   * verifies the service key + payload after the write
set -euo pipefail
cd "$(dirname "$0")/.."

SER=${ANDROID_SERIAL:?set ANDROID_SERIAL}
ROOT=$PWD
PAY="$ROOT/payload/OdinStage.cmd"
W=/mnt/win
STAMP=$(date +%Y%m%d-%H%M%S)

say() { printf '\n== %s\n' "$*"; }

say "[0/6] preflight"
adb -s $SER get-state
adb -s $SER shell 'grep " /mnt/win " /proc/mounts || echo WIN_UNMOUNTED'
[ -f "$PAY" ] || { echo "!! missing $PAY"; exit 1; }
ls -l "$PAY"

say "[1/6] mount win rw"
adb -s $SER shell "mkdir -p $W; grep -q ' /mnt/win ' /proc/mounts || mount.ntfs /dev/block/by-name/win $W; sleep 1
  grep ' /mnt/win ' /proc/mounts | grep -q ' rw,' && echo RW_OK || { echo '!! not rw'; exit 1; }"

say "[2/6] confirm payload dir on the volume"
adb -s $SER shell "ls $W/OdinDrivers/*.inf 2>/dev/null | wc -l; find $W/OdinDrivers -name '*.inf' | wc -l"

say "[3/6] backup SYSTEM hive to host"
mkdir -p "$ROOT/backup"
adb -s $SER pull "$W/Windows/System32/config/SYSTEM" "$ROOT/backup/SYSTEM.pre-odinstage-$STAMP.hive"
ls -l "$ROOT/backup/SYSTEM.pre-odinstage-$STAMP.hive"
LOCAL=/tmp/SYSTEM.odinstage.hive
cp "$ROOT/backup/SYSTEM.pre-odinstage-$STAMP.hive" "$LOCAL"

say "[4/6] edit local hive copy: Services\\OdinStage"
K='ControlSet001\Services\OdinStage'
"$ROOT/tools/hiveset" "$LOCAL" mkdir "$K"
"$ROOT/tools/hiveset" "$LOCAL" set-sz       "$K" DisplayName  "Odin Stage"
"$ROOT/tools/hiveset" "$LOCAL" set-dword    "$K" Type         0x10
"$ROOT/tools/hiveset" "$LOCAL" set-dword    "$K" Start        2
"$ROOT/tools/hiveset" "$LOCAL" set-dword    "$K" ErrorControl 1
"$ROOT/tools/hiveset" "$LOCAL" set-sz       "$K" ImagePath    '%SystemRoot%\System32\cmd.exe /c C:\OdinStage.cmd'
"$ROOT/tools/hiveset" "$LOCAL" set-sz       "$K" ObjectName   'LocalSystem'
echo "--- written values ---"
"$ROOT/tools/hiveset" "$LOCAL" ls "$K"

say "[5/6] push payload + hive back"
adb -s $SER push "$PAY" "$W/OdinStage.cmd"
adb -s $SER push "$LOCAL" "$W/Windows/System32/config/SYSTEM"
adb -s $SER shell "sync; ls -l $W/OdinStage.cmd $W/Windows/System32/config/SYSTEM; md5sum $W/Windows/System32/config/SYSTEM"
echo "local md5: $(md5 -q "$LOCAL")"
echo "local size: $(stat -f%z "$LOCAL")"

say "[6/6] verify + unmount"
adb -s $SER shell "ls -l $W/Windows/System32/config/SYSTEM $W/OdinStage.cmd; ls $W/OdinDrivers | head -5"
adb -s $SER shell "sync; umount $W; sleep 1; grep ' /mnt/win ' /proc/mounts || echo UNMOUNTED"
echo INJECT_STAGE_DONE
