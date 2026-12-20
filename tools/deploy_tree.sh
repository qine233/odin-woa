#!/usr/bin/env bash
# deploy_tree.sh - put the QEMU-built, OOBE-completed Windows 11 26300 tree onto the
# phone's win partition.
#
# Why tar and not dd: the phone's UFS reports 4096-byte logical sectors while the QEMU
# disk is 512, so a raw 512-sector NTFS image cannot be used there.  We therefore let the
# *device* create the filesystem (mkfs.ntfs, 4096) and stream the file tree in.
#
# DESTRUCTIVE: reformats /dev/block/by-name/win (208 GiB).  ESP is NOT touched.
# ESP byte-for-byte backup already exists at /tmp/espchk/esp.img (md5 f439739b...).
# Usage: deploy_tree.sh /tmp/qemu25
set -euo pipefail
cd "$(dirname "$0")/.."

TREE="${1:-/tmp/qemu25}"
SER=${ANDROID_SERIAL:?set ANDROID_SERIAL}
ESP_MD5=f439739b9c8cb62462d4c94846806a66

say() { printf '\n== %s\n' "$*"; }

say "[0/7] preflight"
[ -f "$TREE/Windows/System32/ntoskrnl.exe" ]   || { echo "!! no ntoskrnl in $TREE"; exit 1; }
[ -f "$TREE/Windows/System32/winload.efi" ]    || { echo "!! no winload.efi";  exit 1; }
[ -f "$TREE/Windows/System32/config/SYSTEM" ]  || { echo "!! no SYSTEM hive";  exit 1; }
[ -f "$TREE/Windows/System32/config/SOFTWARE" ]|| { echo "!! no SOFTWARE hive";exit 1; }
[ -d "$TREE/Users/MIX4" ]                      || echo "   warn: Users/MIX4 missing"
echo "   tree: $(du -sh "$TREE" | cut -f1)  files: $(find "$TREE" -type f | wc -l | tr -d ' ')"
echo "   appledouble leftovers: $(find "$TREE" -name '._*' | wc -l | tr -d ' ')"
adb -s $SER get-state
echo "   esp backup md5 check:"
md5 -q /tmp/espchk/esp.img 2>/dev/null | sed 's/^/     /' || echo "     (missing, continuing anyway)"
adb -s $SER shell 'grep " /mnt/win " /proc/mounts || echo WIN_UNMOUNTED'

say "[1/7] unmount win"
adb -s $SER shell 'umount /mnt/win 2>/dev/null; umount -l /mnt/win 2>/dev/null; sleep 1;
  if grep -q " /mnt/win " /proc/mounts; then echo "!! still mounted"; exit 1; else echo WIN_UNMOUNTED; fi'

say "[2/7] ESP left untouched (backup already on host)"
echo "   expected md5 $ESP_MD5"

say "[3/7] mkfs.ntfs (DESTRUCTIVE, 208 GiB)"
adb -s $SER shell 'mkfs.ntfs -Q -F -L Windows /dev/block/by-name/win 2>&1 | tail -6'

say "[4/7] verify on-device sector size is 4096"
adb -s $SER shell 'dd if=/dev/block/by-name/win bs=512 count=1 2>/dev/null' \
  | python3 -c 'import sys;d=sys.stdin.buffer.read(11);print("   bps from host read:",int.from_bytes(d[11:13],"little"))'
adb -s $SER shell 'dd if=/dev/block/by-name/win bs=512 count=1 2>/dev/null | od -An -tu1 -j11 -N2'

say "[5/7] mount rw + stream tree (~17 GB / 155k files, 20-60 min)"
adb -s $SER shell 'mkdir -p /mnt/win; mount.ntfs /dev/block/by-name/win /mnt/win'
adb -s $SER shell 'grep " /mnt/win " /proc/mounts | grep -q " rw," && echo RW_OK || { echo "!! not rw"; exit 1; }'
COPYFILE_DISABLE=1 tar --no-xattrs --no-acls --no-fflags -cf - -C "$TREE" . \
  | adb -s $SER shell 'cd /mnt/win && tar -x -o -f - && echo TAR_OK'

say "[6/7] verify"
adb -s $SER shell 'sync; chown -R 0:0 /mnt/win 2>/dev/null; sync'
adb -s $SER shell 'ls /mnt/win | tr "\n" " "; echo'
adb -s $SER shell 'ls -l /mnt/win/Windows/System32/ntoskrnl.exe /mnt/win/Windows/System32/winload.efi /mnt/win/Windows/System32/config/SYSTEM /mnt/win/Windows/System32/config/SOFTWARE /mnt/win/Windows/Setup/Scripts/SetupComplete.cmd 2>&1'
adb -s $SER shell 'echo "files: $(find /mnt/win -type f | wc -l)"; echo "mb: $(( $(du -sk /mnt/win | cut -f1) / 1024 ))"'

say "[7/7] unmount"
adb -s $SER shell 'sync; umount /mnt/win; grep " /mnt/win " /proc/mounts || echo UNMOUNTED'
echo DEPLOY_TREE_DONE
