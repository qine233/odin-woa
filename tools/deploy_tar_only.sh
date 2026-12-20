#!/usr/bin/env bash
# deploy_tar_only.sh - re-stream the tree onto an already-formatted, already-mounted win volume.
#
# Why GNU tar: bsdtar (macOS /usr/bin/tar) encodes long hardlink targets with its own
# "././@LongHardLink" placeholder, which the phone's toybox tar does not understand
# (5 506 "can't link" failures, all in Windows/WinSxS/Manifests).  GNU tar uses the
# standard "././@LongLink" ('L'/'K') convention, and we additionally pass
# --hard-dereference so every path carries its own data (no reader-dependent link
# semantics at all).  Costs ~+12 GB of transfer, buys a guaranteed-complete tree.
set -euo pipefail
cd "$(dirname "$0")/.."

TREE="${1:-/tmp/qemu25}"
SER=${ANDROID_SERIAL:?set ANDROID_SERIAL}
GTAR=/opt/homebrew/bin/gtar

say() { printf '\n== %s\n' "$*"; }

say "[0/5] preflight"
[ -x "$GTAR" ] || { echo "!! $GTAR missing (brew install gnu-tar)"; exit 1; }
adb -s $SER get-state
adb -s $SER shell 'grep " /mnt/win " /proc/mounts || echo NOT_MOUNTED'

say "[1/5] ensure mounted rw"
adb -s $SER shell 'mkdir -p /mnt/win; grep -q " /mnt/win " /proc/mounts || mount.ntfs /dev/block/by-name/win /mnt/win; sleep 1;
  grep " /mnt/win " /proc/mounts | grep -q " rw," && echo RW_OK || { echo "!! not rw"; exit 1; }'

say "[2/5] clear the previous partial extraction"
adb -s $SER shell 'cd /mnt/win && for d in * .[!.]*; do [ -e "$d" ] && rm -rf "$d"; done; ls -a /mnt/win | tr "\n" " "; echo'

say "[3/5] stream with GNU tar (--format=gnu --hard-dereference)"
COPYFILE_DISABLE=1 "$GTAR" --format=gnu --hard-dereference --numeric-owner \
  --exclude='._*' --exclude='.DS_Store' \
  -cf - -C "$TREE" . \
  | adb -s $SER shell 'cd /mnt/win && tar -x -o -f - 2>&1 | tail -40; echo TAR_DONE'

say "[4/5] verify"
adb -s $SER shell 'sync'
echo "   local : $(find "$TREE" -type f | wc -l | tr -d ' ') files, $(du -sh "$TREE" | cut -f1)"
adb -s $SER shell 'echo "   device: $(find /mnt/win -type f | wc -l) files, $(( $(du -sk /mnt/win | cut -f1) / 1024 )) MB"'
echo "   key files:"
adb -s $SER shell 'ls -l /mnt/win/Windows/System32/ntoskrnl.exe /mnt/win/Windows/System32/winload.efi /mnt/win/Windows/System32/config/SYSTEM /mnt/win/Windows/System32/config/SOFTWARE /mnt/win/Windows/Setup/Scripts/SetupComplete.cmd 2>&1'
echo "   md5 compare (ntoskrnl.exe):"
echo "     local : $(md5 -q "$TREE/Windows/System32/ntoskrnl.exe")"
adb -s $SER shell 'md5sum /mnt/win/Windows/System32/ntoskrnl.exe 2>/dev/null || echo "     device: (no md5sum)"'
echo "   winsxs manifests present:"
adb -s $SER shell 'ls /mnt/win/Windows/WinSxS/Manifests 2>/dev/null | wc -l'

say "[5/5] chown + unmount"
adb -s $SER shell 'chown -R 0:0 /mnt/win 2>/dev/null; sync'
adb -s $SER shell 'sync; umount /mnt/win; grep " /mnt/win " /proc/mounts || echo UNMOUNTED'
echo DEPLOY_TAR_ONLY_DONE
