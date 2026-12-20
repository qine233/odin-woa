#!/usr/bin/env bash
# deploy_qemu_win.sh - take the Windows install that QEMU produced and put it on the
# phone: rebuild the NTFS filesystem on /dev/block/by-name/win, stream the fresh file
# tree in with tar, and refresh the ESP boot files.
#
# Usage: deploy_qemu_win.sh <qemu-disk.img>
#   requires DEV=<device-serial> in recovery with adb, and the image mounted nowhere.
set -euo pipefail
cd "$(dirname "$0")/.."

IMG="${1:?usage: deploy_qemu_win.sh <qemu-disk.img>}"
VOL=/tmp/win25-vol.img
TREE=/tmp/qemu25
ESPIMG=/tmp/win25-esp.img

echo "== [1/6] slice partitions out of $IMG"
python3 - "$IMG" "$VOL" "$ESPIMG" <<'PY'
import struct, sys, subprocess, json
img, vol, espimg = sys.argv[1], sys.argv[2], sys.argv[3]
ss = 512
f = open(img, "rb"); f.seek(ss); h = f.read(92)
assert h[:8] == b"EFI PART", "no GPT"
ent = struct.unpack_from("<Q", h, 72)[0]; n = struct.unpack_from("<I", h, 80)[0]
f.seek(ent * ss); parts = []
for _ in range(n):
    e = f.read(128)
    if e[:16] == b"\x00" * 16: continue
    name = e[56:128].decode("utf-16le").rstrip("\x00")
    first, last = struct.unpack_from("<QQ", e, 32)
    parts.append((name, first * ss, (last - first + 1) * ss))
for name, off, size in parts:
    print(f"   {name:28s} off={off} size={size/1e9:.2f}GB")
win = [p for p in parts if "Basic" in p[0]][0]
esp = [p for p in parts if "EFI" in p[0]][0]
for src, dst, p in ((img, vol, win), (img, espimg, esp)):
    subprocess.run(["dd", f"if={src}", f"of={dst}", "bs=1m",
                    f"skip={p[1]//1048576}", f"count={p[2]//1048576}"],
                   check=True, stderr=subprocess.DEVNULL)
print(json.dumps({"vol": vol, "esp": espimg}))
PY

echo "== [2/6] extract NTFS tree with 7z -> $TREE"
rm -rf "$TREE"; mkdir -p "$TREE"
7z x -y -o"$TREE" "$VOL" >/tmp/7z-win.log 2>&1 || { tail -20 /tmp/7z-win.log; exit 1; }
du -sh "$TREE"; find "$TREE" -type f | wc -l
[ -f "$TREE/Windows/System32/ntoskrnl.exe" ] || { echo "!! tree incomplete"; exit 1; }
[ -f "$TREE/Windows/System32/config/SYSTEM" ] || { echo "!! no SYSTEM hive"; exit 1; }

echo "== [3/6] fsck + mkfs.ntfs on /dev/block/by-name/win  (DESTRUCTIVE)"
adb shell 'umount /mnt/win 2>/dev/null; umount -l /mnt/win 2>/dev/null; grep " /mnt/win " /proc/mounts && { echo "!! still mounted"; exit 1; } || echo WIN_UNMOUNTED;  which mkfs.ntfs || ls /sbin/*mkfs* /system/bin/*mkfs* 2>/dev/null | head'
adb shell 'mkfs.ntfs -Q -F -L Windows /dev/block/by-name/win 2>&1 | tail -3'

echo "== [4/6] mount + stream tar (COPYFILE_DISABLE=1)"
adb shell 'mkdir -p /mnt/win; mount.ntfs /dev/block/by-name/win /mnt/win 2>&1 | head -2'
adb shell 'grep " /mnt/win " /proc/mounts' | grep -q " rw," || { echo "!! win not rw"; exit 1; }
COPYFILE_DISABLE=1 tar -cf - -C "$TREE" . | adb shell 'cd /mnt/win && tar -xf -'
echo "   tar done"
adb shell 'sync'
adb shell 'ls /mnt/win | tr "\n" " "; echo; ls -l /mnt/win/Windows/System32/ntoskrnl.exe /mnt/win/Windows/System32/config/SYSTEM | tail -2'
adb shell 'du -sk /mnt/win | cut -f1; find /mnt/win -type f | wc -l'

if [ "${KEEP_ESP:-1}" = "1" ]; then
echo "== [5/6] ESP untouched (KEEP_ESP=1); backup only"
adb shell 'mkdir -p /mnt/esp; mount -t vfat /dev/block/by-name/esp /mnt/esp 2>/dev/null; d=/mnt/esp/backup-$(date +%m%d-%H%M); mkdir -p $d; cp -r /mnt/esp/EFI $d/ 2>/dev/null; ls $d; sync; umount /mnt/esp 2>/dev/null; echo esp-untouched-unmounted'
else
echo "== [5/6] refresh ESP boot files (backup first)"
adb shell 'mkdir -p /mnt/esp; mount -t vfat /dev/block/by-name/esp /mnt/esp 2>/dev/null; d=/mnt/esp/backup-$(date +%m%d-%H%M); mkdir -p $d; cp -r /mnt/esp/EFI $d/ 2>/dev/null; ls /mnt/esp'
DEV=$(hdiutil attach -imagekey diskimage-class=CRawDiskImage -nomount -noverify "$ESPIMG" | awk '{print $1}' | head -1)
MNTESP=/tmp/esp-mnt; mkdir -p "$MNTESP"
mount -t msdos "$DEV" "$MNTESP" 2>/dev/null || mount -t msdos "${DEV}s2" "$MNTESP"
ls "$MNTESP"
adb push "$MNTESP/EFI" /mnt/esp/ 2>&1 | tail -2
adb shell 'sync; umount /mnt/esp 2>/dev/null; echo esp-unmounted'
umount "$MNTESP" 2>/dev/null || true; hdiutil detach "$DEV" >/dev/null 2>&1 || true
fi

echo "== [6/6] final unmount"
adb shell 'sync; umount /mnt/win 2>/dev/null; grep " /mnt/win " /proc/mounts || echo UNMOUNTED'
echo "DONE"
