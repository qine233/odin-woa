#!/usr/bin/env bash
# diag-dism.sh - re-run ONLY the DISM offline steps (Add-Driver / Apply-Unattend)
# against the already-applied odin-win25.img, with per-step logs copied to the ESP.
# No re-apply of install.wim, so each iteration is ~4 minutes.
set -euo pipefail
export PATH="/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin"
cd "$(dirname "$0")/.."
WORK=win25-work
QEMU=/opt/homebrew/bin/qemu-system-aarch64
QEMU_CODE=/opt/homebrew/share/qemu/edk2-aarch64-code.fd
QEMU_VARS_SRC=/opt/homebrew/share/qemu/edk2-arm-vars.fd

cat > /tmp/startnet-diag.cmd <<'EOF'
@echo off
wpeinit
set LOG=X:\diag.log
set ESP=
set WIN=
set DRV=
set UNATT=
for %%d in (C D E F G H I J K L M N O P Q R T U V Y Z) do call :probe %%d
goto run
:probe
if exist %1:\EFI\Microsoft\Boot\BCD set ESP=%1:\
if exist %1:\Windows\System32\ntoskrnl.exe set WIN=%1:\
if exist %1:\qc8350-drivers set DRV=%1:\qc8350-drivers
if exist %1:\unattend.xml set UNATT=%1:\unattend.xml
goto :eof
:run
echo ESP=%ESP% WIN=%WIN% DRV=%DRV% UNATT=%UNATT% > %LOG%
if "%WIN%"=="" goto end
mkdir %WIN%scratch >nul 2>&1
echo == get-drivers >> %LOG%
dism /Image:%WIN% /Get-Drivers /Format:Table >> %LOG% 2>&1
echo GETDRV_RC=%ERRORLEVEL% >> %LOG%
echo == one-inf >> %LOG%
dism /Image:%WIN% /Add-Driver /Driver:%DRV%\BASE_MINIMAL\SOC\SPMI\qcspmi8350.inf /ForceUnsigned /ScratchDir:%WIN%scratch /LogPath:X:\d1.log /LogLevel:3 >> %LOG% 2>&1
echo ONE_RC=%ERRORLEVEL% >> %LOG%
echo == recurse >> %LOG%
dism /Image:%WIN% /Add-Driver /Driver:%DRV% /Recurse /ForceUnsigned /ScratchDir:%WIN%scratch /LogPath:X:\d2.log /LogLevel:3 >> %LOG% 2>&1
echo RECURSE_RC=%ERRORLEVEL% >> %LOG%
echo == unattend >> %LOG%
dism /Image:%WIN% /Apply-Unattend:%UNATT% /ScratchDir:%WIN%scratch /LogPath:X:\d3.log >> %LOG% 2>&1
echo UNATT_RC=%ERRORLEVEL% >> %LOG%
:end
copy /Y X:\d1.log %ESP%d1.log >nul 2>&1
copy /Y X:\d2.log %ESP%d2.log >nul 2>&1
copy /Y X:\d3.log %ESP%d3.log >nul 2>&1
copy /Y %WIN%Windows\Logs\DISM\dism.log %ESP%dismfull.log >nul 2>&1
copy /Y %LOG% %ESP%diag.log >nul 2>&1
echo DIAGDONE > %ESP%DIAG_DONE.txt
wpeutil shutdown
EOF

python3 -c "p='/tmp/startnet-diag.cmd';d=open(p,'rb').read().replace(b'\r\n',b'\n').replace(b'\n',b'\r\n');open(p,'wb').write(d)"

echo "== [1/3] patch boot.wim startnet.cmd"
wimlib-imagex update "$WORK/media/sources/boot.wim" 1 \
  --command="add /tmp/startnet-diag.cmd /Windows/System32/startnet.cmd"

echo "== [2/3] rebuild winpe.img"
rm -f "$WORK/winpe-diag.img"
truncate -s 3500M "$WORK/winpe-diag.img"
DEV=$(hdiutil attach -imagekey diskimage-class=CRawDiskImage -nomount "$WORK/winpe-diag.img" | awk '{print $1}' | head -n1)
diskutil partitionDisk "$DEV" GPT FAT32 "WINPEDG" 100% >/dev/null
[ -d /Volumes/WINPEDG ] || diskutil mount "${DEV}s2" >/dev/null 2>&1
cp -R "$WORK/media/." /Volumes/WINPEDG/
sync
hdiutil detach "$DEV" >/dev/null

echo "== [3/3] QEMU diag pass"
cp "$QEMU_VARS_SRC" "$WORK/efivars-diag.fd"
rm -f "$WORK/diag-serial.log"
$QEMU -M virt,highmem=on -accel hvf -cpu host -smp 4 -m 4096 \
  -drive if=pflash,format=raw,readonly=on,file="$QEMU_CODE" \
  -drive if=pflash,format=raw,file="$WORK/efivars-diag.fd" \
  -device nvme,id=nvme0,serial=WINPEDG \
  -drive if=none,id=d0,format=raw,file="$WORK/winpe-diag.img" \
  -device nvme-ns,drive=d0,bus=nvme0,bootindex=1 \
  -device nvme,id=nvme1,serial=WINSRC1 \
  -drive if=none,id=d1,format=raw,file="$WORK/install-src.img" \
  -device nvme-ns,drive=d1,bus=nvme1 \
  -device nvme,id=nvme2,serial=ODIN2 \
  -drive if=none,id=d2,format=raw,file="$WORK/odin-win25.img" \
  -device nvme-ns,drive=d2,bus=nvme2 \
  -device ramfb -display none -serial file:"$WORK/diag-serial.log" &
P1=$!
for i in $(seq 1 90); do kill -0 $P1 2>/dev/null || break; sleep 10; done
kill $P1 2>/dev/null || true; wait $P1 2>/dev/null || true
echo "   diag pass exited"
dd if="$WORK/odin-win25.img" of=/tmp/odin-esp-diag.img bs=1m skip=1 count=64 2>/dev/null || true
ls -l /tmp/odin-esp-diag.img
echo DIAG_PASS_DONE
