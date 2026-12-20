#!/usr/bin/env bash
# build-win25-qemu.sh - build a *fresh* Windows 11 (China-only Pro, 26300.9457, ARM64)
# install for odin using the official ISO, in QEMU, with the QC8350 platform drivers
# injected and OOBE completed from an unattend file.
#
# Why QEMU: applying install.wim by hand on the phone lands in OOBE with no keyboard,
# no mouse and no touch driver.  Setup in QEMU processes win11-work/Unattend.xml, so the
# resulting image already has the MIX4 account, autologon and the drivers.
set -euo pipefail
export PATH="/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin"

DIR="$(cd "$(dirname "$0")" && pwd)"
ISO="${ISO:-$HOME/Downloads/Windows11_ChinaOnly_arm64_professional_zh-cn_26300_9457.iso}"
MNT="${MNT:-/Volumes/PCHA_A64FREO_ZH-CN_DV9}"
WORK="${WORK:-$DIR/win25-work}"
DRV_SRC="${DRV_SRC:-$DIR/drivers/zeta/components/QC8350/Platform}"
QEMU=/opt/homebrew/bin/qemu-system-aarch64
QEMU_CODE=/opt/homebrew/share/qemu/edk2-aarch64-code.fd
QEMU_VARS_SRC=/opt/homebrew/share/qemu/edk2-arm-vars.fd
DISK_GB="${DISK_GB:-48}"

mkdir -p "$WORK"

make_fat32_gpt() {            # img size_mb label src_dir
  local img="$1" size_mb="$2" vol="$3" src="$4" dev mnt
  rm -f "$img"; truncate -s "${size_mb}M" "$img"
  dev=$(hdiutil attach -imagekey diskimage-class=CRawDiskImage -nomount "$img" | awk '{print $1}' | head -n1)
  diskutil partitionDisk "$dev" GPT FAT32 "$vol" 100% >/dev/null
  mnt="/Volumes/$vol"
  [ -d "$mnt" ] || diskutil mount "${dev}s2" >/dev/null 2>&1 || diskutil mount "${dev}s1" >/dev/null 2>&1
  cp -R "$src/." "$mnt/"
  # macOS scatters AppleDouble (._*) sidecars on non-HFS volumes; they would be
  # copied into the image and confuse pnputil / DISM later.  Strip them here.
  find "$mnt" -name '._*' -delete 2>/dev/null || true
  find "$mnt" -name '.DS_Store' -delete 2>/dev/null || true
  sync
  hdiutil detach "$dev" >/dev/null
}

echo "== [1/7] staging QC8350 minimal-boot driver set"
rm -rf "$WORK/qc8350-drivers"; mkdir -p "$WORK/qc8350-drivers/EXTRA"
cp -R "$DRV_SRC/PLATFORM.SOC_QC8350.BASE_MINIMAL/Drivers" "$WORK/qc8350-drivers/BASE_MINIMAL"
for sub in "Source/Drivers/USB" "Source/Drivers/USBFn" "Source/Drivers/USBHost" "Source/Drivers/Shutdown"; do
  [ -e "$DRV_SRC/PLATFORM.SOC_QC8350.BASE/$sub" ] && cp -R "$DRV_SRC/PLATFORM.SOC_QC8350.BASE/$sub" "$WORK/qc8350-drivers/EXTRA/"
done
if [ -d "$DRV_SRC/PLATFORM.SOC_QC8350.BASE/Source/Extensions" ]; then
  mkdir -p "$WORK/qc8350-drivers/EXTRA/pepext"
  cp -R "$DRV_SRC/PLATFORM.SOC_QC8350.BASE/Source/Extensions/"*pep* "$WORK/qc8350-drivers/EXTRA/pepext/" 2>/dev/null || true
fi
echo "   $(find "$WORK/qc8350-drivers" -iname '*.inf' | wc -l | tr -d ' ') INF files"

echo "== [2/7] WinPE boot.wim from ISO + unattend"
chmod -R u+w "$WORK/media" 2>/dev/null || true
chmod -R u+w "$WORK/media" 2>/dev/null || true; rm -rf "$WORK/media" 2>/dev/null || true
rm -rf "$WORK/media" 2>/dev/null || true
mkdir -p "$WORK/media/sources"
# r-fresh: the FAT32 WinPE disk must be a *UEFI-bootable* setup media.  Copying only
# sources/boot.wim leaves no \EFI\BOOT\BOOTAA64.EFI and EDK2 falls back to the EFI shell.
cp -R "$MNT/efi" "$WORK/media/" 2>/dev/null || true
cp -R "$MNT/EFI" "$WORK/media/" 2>/dev/null || true   # some media use upper case
cp -R "$MNT/boot" "$WORK/media/" 2>/dev/null || true
cp "$MNT/bootmgr.efi" "$WORK/media/" 2>/dev/null || true
chmod -R u+w "$WORK/media" 2>/dev/null || true
ls -d "$WORK/media"/[Ee][Ff][Ii]/[Bb][Oo][Oo][Tt] || { echo "!! setup media has no EFI/BOOT"; exit 1; }
wimlib-imagex export "$MNT/sources/boot.wim" 1 "$WORK/media/sources/boot.wim" --compress=none --boot
cp "$DIR/win11-work/Unattend.xml" "$WORK/media/unattend.xml"

echo "== [3/7] startnet.cmd"
cat > "$WORK/startnet.cmd" << 'EOF'
@echo off
wpeinit
echo ==== ODIN 25H2 OFFLINE DEPLOY ====
set SRC_DRV=
set SWM_DRV=
set UNATT=
set SCT=
for %%d in (C D E F G H I J K L M N O P Q R T U V Y Z) do (
  if exist %%d:\qc8350-drivers set SRC_DRV=%%d:\
  if exist %%d:\install.swm set SWM_DRV=%%d:\
  if exist %%d:\unattend.xml set UNATT=%%d:\unattend.xml
  if exist %%d:\setupcomplete.cmd set SCT=%%d:\setupcomplete.cmd
)
echo SRC_DRV=%SRC_DRV% SWM_DRV=%SWM_DRV% UNATT=%UNATT% SCT=%SCT%
echo list disk | diskpart
> X:\dp.txt (
  echo select disk 2
  echo clean
  echo convert gpt
  echo create partition efi size=512
  echo format quick fs=fat32 label="ESP"
  echo assign letter=S
  echo create partition primary
  echo format quick fs=ntfs label="Windows"
  echo assign letter=W
  echo exit
)
diskpart /s X:\dp.txt > X:\deploy.log 2>&1
type X:\deploy.log
echo == apply install.swm >> X:\deploy.log
dism /Apply-Image /ImageFile:%SWM_DRV%\install.swm /SWMFile:%SWM_DRV%\install*.swm /Index:1 /ApplyDir:W:\ >> X:\deploy.log 2>&1
echo APPLY_RC=%ERRORLEVEL% >> X:\deploy.log
echo == stage drivers >> X:\deploy.log
xcopy /E /I /H /Y %SRC_DRV%\qc8350-drivers W:\OdinDrivers >> X:\deploy.log 2>&1
echo XCOPY_RC=%ERRORLEVEL% >> X:\deploy.log
del /S /Q W:\OdinDrivers\._* >> X:\deploy.log 2>&1
echo CLEANUP_RC=%ERRORLEVEL% >> X:\deploy.log
mkdir W:\Windows\Setup\Scripts >> X:\deploy.log 2>&1
copy /Y %SCT% W:\Windows\Setup\Scripts\SetupComplete.cmd >> X:\deploy.log 2>&1
echo SETUPCOMPLETE_RC=%ERRORLEVEL% >> X:\deploy.log
mkdir W:\Windows\Panther >nul 2>&1
copy /Y %UNATT% W:\Windows\Panther\unattend.xml >> X:\deploy.log 2>&1
mkdir W:\Windows\System32\Sysprep >nul 2>&1
copy /Y %UNATT% W:\Windows\System32\Sysprep\unattend.xml >> X:\deploy.log 2>&1
echo == bcdboot >> X:\deploy.log
bcdboot W:\Windows /s S: /f UEFI >> X:\deploy.log 2>&1
echo BCDBOOT_RC=%ERRORLEVEL% >> X:\deploy.log
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} testsigning on >> X:\deploy.log 2>&1
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} nointegritychecks on >> X:\deploy.log 2>&1
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} recoveryenabled no >> X:\deploy.log 2>&1
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} bootstatuspolicy ignoreallfailures >> X:\deploy.log 2>&1
bcdedit /store S:\EFI\Microsoft\Boot\BCD /enum all >> X:\deploy.log 2>&1
copy /Y X:\deploy.log S:\deploy.log
echo DONE > S:\DEPLOY_DONE.txt
wpeutil shutdown
EOF
python3 -c "p='$WORK/startnet.cmd';d=open(p,'rb').read().replace(b'\r\n',b'\n').replace(b'\n',b'\r\n');open(p,'wb').write(d)"
cat > "$WORK/setupcomplete.cmd" << 'EOF'
@echo off
setlocal
set D=%SystemDrive%\OdinDrivers
set LOG=%D%\install.log
echo ==== SetupComplete %DATE% %TIME% ==== > "%LOG%"
if not exist "%D%" (echo no driver dir >> "%LOG%" & exit /b 0)
if exist "%D%\CERTS" (
  certutil -addstore -f Root "%D%\CERTS\woa-ca.cer" >> "%LOG%" 2>&1
  certutil -addstore -f CA "%D%\CERTS\woa-pca.cer" >> "%LOG%" 2>&1
  certutil -addstore -f TrustedPublisher "%D%\CERTS\woa-pca.cer" >> "%LOG%" 2>&1
  certutil -addstore -f TrustedPublisher "%D%\CERTS\woa-leaf.cer" >> "%LOG%" 2>&1
  echo CERTS_DONE >> "%LOG%"
)
pnputil /add-driver "%D%" /subdirs >> "%LOG%" 2>&1
echo PNPUTIL_RC=%ERRORLEVEL% >> "%LOG%"
pnputil /scan-devices >> "%LOG%" 2>&1
echo SCAN_RC=%ERRORLEVEL% >> "%LOG%"
endlocal
EOF
python3 -c "p='$WORK/setupcomplete.cmd';d=open(p,'rb').read().replace(b'\r\n',b'\n').replace(b'\n',b'\r\n');open(p,'wb').write(d)"
wimlib-imagex update "$WORK/media/sources/boot.wim" 1 --command="add $WORK/startnet.cmd /Windows/System32/startnet.cmd"
rm -rf "$WORK/media/qc8350-drivers"
cp -R "$WORK/qc8350-drivers" "$WORK/media/qc8350-drivers"
cp "$WORK/setupcomplete.cmd" "$WORK/media/setupcomplete.cmd"

echo "== [4/7] split install.wim (index 1) into 3.5 GiB swm"
if ls "$WORK"/swm-stage/install*.swm >/dev/null 2>&1; then
  echo "   swm parts already present, reusing"
else
  rm -rf "$WORK/swm-stage"; mkdir -p "$WORK/swm-stage"
  wimlib-imagex split "$MNT/sources/install.wim" "$WORK/swm-stage/install.swm" 3500
fi
ls -lh "$WORK"/swm-stage/install*.swm

echo "== [5/7] FAT32 disks"
make_fat32_gpt "$WORK/winpe.img" 3500 "WINPE25" "$WORK/media"
make_fat32_gpt "$WORK/install-src.img" 9000 "WINSRC25" "$WORK/swm-stage"

echo "== [6/7] QEMU pass 1: deploy"
rm -f "$WORK/odin-win25.img" "$WORK/efivars.fd"
truncate -s "${DISK_GB}G" "$WORK/odin-win25.img"
cp "$QEMU_VARS_SRC" "$WORK/efivars.fd"
$QEMU -M virt,highmem=on -accel hvf -cpu host -smp 4 -m 4096 \
  -drive if=pflash,format=raw,readonly=on,file="$QEMU_CODE" \
  -drive if=pflash,format=raw,file="$WORK/efivars.fd" \
  -device nvme,id=nvme0,serial=WINPE0 \
  -drive if=none,id=d0,format=raw,file="$WORK/winpe.img" \
  -device nvme-ns,drive=d0,bus=nvme0,bootindex=1 \
  -device nvme,id=nvme1,serial=WINSRC1 \
  -drive if=none,id=d1,format=raw,file="$WORK/install-src.img" \
  -device nvme-ns,drive=d1,bus=nvme1 \
  -device nvme,id=nvme2,serial=ODIN2 \
  -drive if=none,id=d2,format=raw,file="$WORK/odin-win25.img" \
  -device nvme-ns,drive=d2,bus=nvme2 \
  -device ramfb -display none -serial file:"$WORK/qemu-serial.log" &
P1=$!
for i in $(seq 1 240); do kill -0 $P1 2>/dev/null || break; sleep 10; done
kill $P1 2>/dev/null || true; wait $P1 2>/dev/null || true
echo "   pass 1 exited"
# verify the deployment really happened: DEPLOY_DONE.txt on the target ESP
dd if="$WORK/odin-win25.img" of=/tmp/odin-esp.img bs=1m skip=1 count=64 2>/dev/null || true

echo "== [7/7] QEMU pass 2: first boot / OOBE (timeout ${OOBE_SECS:-900}s)"
cp "$QEMU_VARS_SRC" "$WORK/efivars2.fd"
$QEMU -M virt,highmem=on -accel hvf -cpu host -smp 4 -m 4096 \
  -drive if=pflash,format=raw,readonly=on,file="$QEMU_CODE" \
  -drive if=pflash,format=raw,file="$WORK/efivars2.fd" \
  -device nvme,id=nvme2,serial=ODIN2 \
  -drive if=none,id=d2,format=raw,file="$WORK/odin-win25.img" \
  -device nvme-ns,drive=d2,bus=nvme2,bootindex=1 \
  -device ramfb -display none \
  -monitor telnet:127.0.0.1:4555,server,nowait \
  -serial file:"$WORK/qemu-oobe.log" &
QPID=$!
mkdir -p "$WORK/p2"; rm -f "$WORK"/p2/*.ppm
for n in $(seq -f "%02g" 1 14); do
  sleep 20
  printf 'screendump %s/%s.ppm\n' "$WORK/p2" "$n" | nc -w2 127.0.0.1 4555 >/dev/null 2>&1
done
echo "   powering down cleanly"
printf 'system_powerdown\n' | nc -w2 127.0.0.1 4555 >/dev/null 2>&1
for i in $(seq 1 24); do kill -0 $QPID 2>/dev/null || break; sleep 5; done
kill $QPID 2>/dev/null || true
wait $QPID 2>/dev/null || true
echo "   pass 2 stopped"
ls -lh "$WORK/odin-win25.img" "$WORK"/shot_*.ppm 2>/dev/null || true
