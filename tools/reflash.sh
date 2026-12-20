#!/usr/bin/env bash
# reflash.sh - wipe + re-lay the Windows tree onto /dev/block/by-name/win.
#
# Use after the NTFS metadata on the volume has been damaged (e.g. an ntfsfix
# that emptied $LogFile -> bugcheck 0x24 NTFS_FILE_SYSTEM).  Never repairs in
# place: mkfs + tar is ~30 min and gives a provably clean filesystem.
#
# GNU tar with --hard-dereference is mandatory (bsdtar's private
# "@LongHardLink" convention breaks WinSxS hardlinks on toybox tar).
#
#   reflash.sh [tree]        (default /tmp/qemu25)
set -euo pipefail
cd "$(dirname "$0")/.."

TREE="${1:-/tmp/qemu25}"
SER=${ANDROID_SERIAL:?set ANDROID_SERIAL}
GTAR=/opt/homebrew/bin/gtar
W=/mnt/win

say() { printf '\n== %s\n' "$*"; }

say "[0/6] preflight"
[ -x "$GTAR" ] || { echo "!! $GTAR missing"; exit 1; }
[ -f "$TREE/Windows/System32/ntoskrnl.exe" ] || { echo "!! bad tree"; exit 1; }
echo "   tree: $(du -sh "$TREE" | cut -f1)  files: $(find "$TREE" -type f | wc -l | tr -d ' ')"
echo "   OdinStage.cmd present: $( [ -f "$TREE/OdinStage.cmd" ] && echo yes || echo NO )"
adb -s $SER get-state

say "[1/6] unmount win"
adb -s $SER shell "umount $W 2>/dev/null; umount -l $W 2>/dev/null; sleep 1;
  if grep -q ' /mnt/win ' /proc/mounts; then echo '!! still mounted'; exit 1; else echo WIN_UNMOUNTED; fi"

say "[2/6] mkfs.ntfs (DESTRUCTIVE)"
adb -s $SER shell "mkfs.ntfs -Q -F -L Windows /dev/block/by-name/win 2>&1 | tail -4"

say "[3/6] mount rw"
adb -s $SER shell "mkdir -p $W; mount.ntfs /dev/block/by-name/win $W; sleep 1;
  grep ' /mnt/win ' /proc/mounts | grep -q ' rw,' && echo RW_OK || { echo '!! not rw'; exit 1; }"

say "[4/6] stream (GNU tar, hard-dereference)"
COPYFILE_DISABLE=1 "$GTAR" --format=gnu --hard-dereference --numeric-owner \
  --exclude='._*' --exclude='.DS_Store' \
  -cf - -C "$TREE" . \
  | adb -s $SER shell "cd $W && tar -x -o -f - 2>&1 | tail -20; echo TAR_DONE"

say "[5/6] verify"
adb -s $SER shell "sync"
echo "   local files : $(find "$TREE" -type f | wc -l | tr -d ' ')"
adb -s $SER shell "echo \"   device files: \$(find $W -type f | wc -l)\""
adb -s $SER shell "ls -l $W/OdinStage.cmd $W/Windows/System32/config/SYSTEM $W/Windows/System32/winload.efi $W/Windows/System32/ntoskrnl.exe"
echo "   SYSTEM md5  local : $(md5 -q "$TREE/Windows/System32/config/SYSTEM")"
adb -s $SER shell "md5sum $W/Windows/System32/config/SYSTEM"

say "[6/6] unmount"
adb -s $SER shell "sync; umount $W; sleep 1; grep ' /mnt/win ' /proc/mounts || echo UNMOUNTED"
echo REFLASH_DONE
