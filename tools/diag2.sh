#!/usr/bin/env bash
# diag2.sh - DISM offline-step diagnosis, output on the ramfb console (screendumps)
# instead of relying on drive letters.  Does NOT re-apply install.wim.
set -euo pipefail
export PATH="/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin"
cd "$(dirname "$0")/.."
WORK=win25-work
QEMU=/opt/homebrew/bin/qemu-system-aarch64
QEMU_CODE=/opt/homebrew/share/qemu/edk2-aarch64-code.fd
QEMU_VARS_SRC=/opt/homebrew/share/qemu/edk2-arm-vars.fd
MON=4557

cat > /tmp/startnet-diag2.cmd <<'EOF'
@echo off
wpeinit
echo ==== DIAG2 ====
set ESP=
set WIN=
set DRV=
set UNATT=
for %%d in (C D E F G H I J K L M N O P Q R S T U V W Y Z) do call :probe %%d
echo RESULT ESP=%ESP% WIN=%WIN% DRV=%DRV% UNATT=%UNATT%
call :delay
if "%WIN%"=="" goto end
mkdir %WIN%scratch >nul 2>&1
echo ======== get-drivers ========
dism /Image:%WIN% /Get-Drivers /Format:Table /LogPath:X:\d1.log
echo GETDRV_RC=%ERRORLEVEL%
call :delay
echo ======== one-inf ========
dism /Image:%WIN% /Add-Driver /Driver:%DRV%\BASE_MINIMAL\SOC\SPMI\qcspmi8350.inf /ForceUnsigned /ScratchDir:%WIN%scratch /LogPath:X:\d2.log
echo ONE_RC=%ERRORLEVEL%
call :delay
echo ======== recurse ========
dism /Image:%WIN% /Add-Driver /Driver:%DRV% /Recurse /ForceUnsigned /ScratchDir:%WIN%scratch /LogPath:X:\d3.log
echo REC_RC=%ERRORLEVEL%
call :delay
echo ======== unattend ========
dism /Image:%WIN% /Apply-Unattend:%UNATT% /ScratchDir:%WIN%scratch /LogPath:X:\d4.log
echo UNATT_RC=%ERRORLEVEL%
call :delay
:end
if not "%ESP%"=="" copy /Y X:\d*.log %ESP% >nul 2>&1
if not "%ESP%"=="" echo DIAGDONE > %ESP%DIAG_DONE.txt
echo ==== DIAG2 END ====
ping -n 40 127.0.0.1 >nul
wpeutil shutdown
:probe
if exist %1:\Windows\System32\ntoskrnl.exe set WIN=%1:\
if exist %1:\EFI\Microsoft\Boot\BCD set ESP=%1:\
if exist %1:\qc8350-drivers set DRV=%1:\qc8350-drivers
if exist %1:\unattend.xml set UNATT=%1:\unattend.xml
goto :eof
:delay
ping -n 22 127.0.0.1 >nul
goto :eof
EOF

python3 -c "p='/tmp/startnet-diag2.cmd';d=open(p,'rb').read().replace(b'\r\n',b'\n').replace(b'\n',b'\r\n');open(p,'wb').write(d)"

echo "== [1/3] patch boot.wim"
wimlib-imagex update "$WORK/media/sources/boot.wim" 1 \
  --command="add /tmp/startnet-diag2.cmd /Windows/System32/startnet.cmd"

echo "== [2/3] rebuild winpe-diag2.img"
rm -f "$WORK/winpe-diag2.img"
truncate -s 3500M "$WORK/winpe-diag2.img"
DEV=$(hdiutil attach -imagekey diskimage-class=CRawDiskImage -nomount "$WORK/winpe-diag2.img" | awk '{print $1}' | head -n1)
diskutil partitionDisk "$DEV" GPT FAT32 "WINPED2" 100% >/dev/null
[ -d /Volumes/WINPED2 ] || diskutil mount "${DEV}s2" >/dev/null 2>&1
cp -R "$WORK/media/." /Volumes/WINPED2/
sync
hdiutil detach "$DEV" >/dev/null

echo "== [3/3] QEMU diag2 pass"
cp "$QEMU_VARS_SRC" "$WORK/efivars-diag2.fd"
rm -f "$WORK"/shotd_*.ppm
$QEMU -M virt,highmem=on -accel hvf -cpu host -smp 4 -m 4096 \
  -drive if=pflash,format=raw,readonly=on,file="$QEMU_CODE" \
  -drive if=pflash,format=raw,file="$WORK/efivars-diag2.fd" \
  -device nvme,id=nvme0,serial=WINPED2 \
  -drive if=none,id=d0,format=raw,file="$WORK/winpe-diag2.img" \
  -device nvme-ns,drive=d0,bus=nvme0,bootindex=1 \
  -device nvme,id=nvme1,serial=WINSRC1 \
  -drive if=none,id=d1,format=raw,file="$WORK/install-src.img" \
  -device nvme-ns,drive=d1,bus=nvme1 \
  -device nvme,id=nvme2,serial=ODIN2 \
  -drive if=none,id=d2,format=raw,file="$WORK/odin-win25.img" \
  -device nvme-ns,drive=d2,bus=nvme2 \
  -device ramfb -display none \
  -monitor telnet:127.0.0.1:$MON,server,nowait \
  -serial file:"$WORK/diag2-serial.log" &
P1=$!
echo "   qemu pid $P1  $(date +%H:%M:%S)"
i=0
while kill -0 $P1 2>/dev/null; do
  i=$((i+1))
  sleep 10
  printf "screendump $PWD/$WORK/shotd_%03d.ppm\n" "$i" | nc -w1 127.0.0.1 $MON >/dev/null 2>&1 || true
  [ $i -gt 60 ] && break
done
wait $P1 2>/dev/null || true
echo "   diag2 qemu exited rc=$? at $(date +%H:%M:%S)  shots=$i"
sleep 2
dd if="$WORK/odin-win25.img" of=/tmp/odin-esp-diag2.img bs=1m skip=1 count=64 2>/dev/null || true
ls -l /tmp/odin-esp-diag2.img
echo DIAG2_PASS_DONE
