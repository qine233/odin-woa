#!/usr/bin/env bash
# finish_tree.sh - after build-win25-qemu.sh exits: slice the volume, extract the tree,
# clear the display cache, and verify everything we intend to deploy.
set -uo pipefail
export PATH="/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin"
cd "$(dirname "$0")/.."
WORK=win25-work
VOL=/tmp/win25-vol.img
TREE=/tmp/qemu25

echo "== [1/6] waiting for build pipeline to finish"
for i in $(seq 1 240); do pgrep -f build-win25-qemu.sh >/dev/null || break; sleep 10; done
date +%H:%M:%S
tail -c 600 "$WORK/../.build-tail" 2>/dev/null || true

echo "== [2/6] last pass-2 frames"
ls -1 "$WORK"/p2/*.ppm 2>/dev/null | tail -3
for f in $(ls -1 "$WORK"/p2/*.ppm 2>/dev/null | tail -2); do
  python3 tools/ppm2png.py "$f" "${f%.ppm}.png" >/dev/null 2>&1 && echo "   ${f%.ppm}.png"
done
echo "--- shutdown evidence"
grep -aiE "ACPI|power|shutdown|Reset" "$WORK/qemu-oobe.log" 2>/dev/null | tail -3 || echo "(no shutdown lines)"

echo "== [3/6] slice NTFS volume"
rm -f "$VOL"
python3 tools/extract_qemu_vol.py "$WORK/odin-win25.img" "$VOL" | tail -4

echo "== [4/6] extract tree with 7z"
rm -rf "$TREE"; mkdir -p "$TREE"
7z x -y -o"$TREE" "$VOL" -x'!pagefile.sys' -x'!hiberfil.sys' -x'!swapfile.sys' >/tmp/7z-x.log 2>&1
echo "   7z rc=$?  files=$(find "$TREE" -type f | wc -l | tr -d ' ')  size=$(du -sh "$TREE" | cut -f1)"
echo "   errors: $(grep -ac '^ERROR' /tmp/7z-x.log) (WOF streams: $(grep -ac WofCompressedData /tmp/7z-x.log))"

echo "== [5/6] clear display cache"
bash tools/clear_display_cache.sh "$TREE"

echo "== [6/6] verify tree"
for p in Windows/System32/ntoskrnl.exe Windows/System32/config/SYSTEM Windows/System32/config/SOFTWARE \
         Users/MIX4/NTUSER.DAT Windows/Setup/Scripts/SetupComplete.cmd Windows/Panther/unattend.xml \
         Windows/System32/winload.efi OdinDrivers/install.log; do
  [ -e "$TREE/$p" ] && printf "   OK   %s\n" "$p" || printf "   MISS %s\n" "$p"
done
echo "   odin infs: $(find "$TREE/OdinDrivers" -name '*.inf' 2>/dev/null | wc -l | tr -d ' ')"
echo "--- pnputil result on target"
python3 - <<'PY'
import os
p="/tmp/qemu25/OdinDrivers/install.log"
if os.path.exists(p):
    t=open(p,'rb').read().decode('gb18030',errors='replace')
    for line in t.splitlines():
        if any(k in line for k in ("驱动程序包总数","已添加驱动程序包数","PNPUTIL_RC","SCAN_RC","CERTS")):
            print("   "+line.strip())
else:
    print("   !! install.log missing")
PY
echo "--- version (SOFTWARE hive)"
if command -v hivexget >/dev/null; then
  for v in CurrentBuild UBR ProductName DisplayVersion BuildLabEx; do
    printf "   %-14s " "$v"
    hivexget "$TREE/Windows/System32/config/SOFTWARE" 'Microsoft\Windows NT\CurrentVersion' 2>/dev/null \
      | grep -a "$v" | head -1 || echo "(n/a)"
  done
fi
echo FINISH_TREE_DONE
