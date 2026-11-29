#!/usr/bin/env bash
set -euo pipefail

export PATH="/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin"

DIR="$(cd "$(dirname "$0")" && pwd)"
ESD="${WINDOWS_ESD:-$HOME/Downloads/26100.4349.250607-1500.ge_release_svc_refresh_CLIENTCONSUMER_RET_A64FRE_zh-cn.esd}"
WORK="${WORK:-$DIR/win11-work}"
DRV_SRC="${DRV_SRC:-$DIR/drivers/zeta/components/QC8350/Platform}"
QEMU_CODE="/opt/homebrew/share/qemu/edk2-aarch64-code.fd"
QEMU_VARS_SRC="/opt/homebrew/share/qemu/edk2-arm-vars.fd"

mkdir -p "$WORK"

echo "== [1/6] Staging clean QC8350 minimal-boot driver set =="
rm -rf "$WORK/qc8350-drivers"
mkdir -p "$WORK/qc8350-drivers"
cp -R "$DRV_SRC/PLATFORM.SOC_QC8350.BASE_MINIMAL/Drivers" "$WORK/qc8350-drivers/BASE_MINIMAL"
mkdir -p "$WORK/qc8350-drivers/EXTRA"
for sub in "Source/Drivers/USB" "Source/Drivers/USBFn" "Source/Drivers/USBHost" "Source/Drivers/Shutdown" "Source/Extensions/qcpepextension8350.inf"; do
  if [ -e "$DRV_SRC/PLATFORM.SOC_QC8350.BASE/$sub" ]; then
    cp -R "$DRV_SRC/PLATFORM.SOC_QC8350.BASE/$sub" "$WORK/qc8350-drivers/EXTRA/"
  fi
done
# Also copy the extension folder cleanly if it's a file vs dir
if [ -d "$DRV_SRC/PLATFORM.SOC_QC8350.BASE/Source/Extensions" ]; then
  mkdir -p "$WORK/qc8350-drivers/EXTRA/pepext"
  cp -R "$DRV_SRC/PLATFORM.SOC_QC8350.BASE/Source/Extensions/"*pep* "$WORK/qc8350-drivers/EXTRA/pepext/" 2>/dev/null || true
fi
echo "Staged $(find "$WORK/qc8350-drivers" -iname '*.inf' | wc -l | tr -d ' ') INF files."

echo "== [2/6] Extracting Windows Setup Media (Index 1) & Windows PE (Index 2) =="
rm -rf "$WORK/media"
mkdir -p "$WORK/media"
wimlib-imagex apply "$ESD" 1 "$WORK/media" --no-acls
mkdir -p "$WORK/media/sources"
wimlib-imagex export "$ESD" 2 "$WORK/media/sources/boot.wim" --compress=none --boot

echo "== [3/6] Injecting automated startnet.cmd into boot.wim =="
cat > "$WORK/startnet.cmd" << 'EOF'
@echo off
wpeinit
echo =========================================
echo  ODIN WOA OFFLINE DEPLOYMENT STARTING
echo =========================================

set SRC_DRV=
set SWM_DRV=
for %%d in (C D E F G H I J K L M N O P Q R T U V Y Z) do (
  if exist %%d:\qc8350-drivers set SRC_DRV=%%d:
  if exist %%d:\install.swm set SWM_DRV=%%d:
)
echo SRC_DRV=%SRC_DRV% SWM_DRV=%SWM_DRV%

echo list disk | diskpart

rem Find the 32 GB target disk (Disk 2) and partition it as GPT: 512MB ESP (S:) + rest NTFS (W:)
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

echo == Applying Windows 11 Pro ARM64 (install.swm) to W:\ == >> X:\deploy.log
dism /Apply-Image /ImageFile:%SWM_DRV%\install.swm /SWMFile:%SWM_DRV%\install*.swm /Index:1 /ApplyDir:W:\ >> X:\deploy.log 2>&1
echo APPLY_RC=%ERRORLEVEL% >> X:\deploy.log

echo == Injecting QC8350 drivers into W:\ == >> X:\deploy.log
dism /Image:W:\ /Add-Driver /Driver:%SRC_DRV%\qc8350-drivers /Recurse /ForceUnsigned >> X:\deploy.log 2>&1
echo DRIVER_RC=%ERRORLEVEL% >> X:\deploy.log

echo == Installing UEFI Boot Manager (bcdboot) to S:\ == >> X:\deploy.log
bcdboot W:\Windows /s S: /f UEFI >> X:\deploy.log 2>&1
echo BCDBOOT_RC=%ERRORLEVEL% >> X:\deploy.log

echo == Configuring BCD for WoA bring-up == >> X:\deploy.log
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} testsigning on >> X:\deploy.log 2>&1
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} nointegritychecks on >> X:\deploy.log 2>&1
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} recoveryenabled no >> X:\deploy.log 2>&1
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} bootstatuspolicy ignoreallfailures >> X:\deploy.log 2>&1
bcdedit /store S:\EFI\Microsoft\Boot\BCD /enum all >> X:\deploy.log 2>&1

copy /Y X:\deploy.log S:\deploy.log
echo DONE > S:\DEPLOY_DONE.txt
wpeutil shutdown
EOF

# Convert startnet.cmd to CRLF
python3 -c 'p="'"$WORK/startnet.cmd"'"; d=open(p,"rb").read().replace(b"\r\n",b"\n").replace(b"\n",b"\r\n"); open(p,"wb").write(d)'
wimlib-imagex update "$WORK/media/sources/boot.wim" 1 --command="add $WORK/startnet.cmd /Windows/System32/startnet.cmd"

echo "== [4/6] Exporting Windows 11 Pro ARM64 (Index 6) to split SWM (<=3.5 GiB chunks for FAT32) =="
rm -f "$WORK/install.wim" "$WORK"/install*.swm
wimlib-imagex export "$ESD" 6 "$WORK/install.wim" --compress=LZX
wimlib-imagex split "$WORK/install.wim" "$WORK/install.swm" 3500
rm -f "$WORK/install.wim"
ls -lh "$WORK"/install*.swm

echo "== [5/6] Creating FAT32 WinPE disk (winpe.img) and Install Source disk (install-src.img) =="
make_fat32_gpt() {
  local img="$1"
  local size_mb="$2"
  local vol_name="$3"
  local src_dir="$4"
  rm -f "$img"
  truncate -s "${size_mb}M" "$img"
  local dev
  dev=$(hdiutil attach -imagekey diskimage-class=CRawDiskImage -nomount "$img" | awk '{print $1}' | head -n 1)
  diskutil partitionDisk "$dev" GPT FAT32 "$vol_name" 100% >/dev/null
  local mnt="/Volumes/$vol_name"
  if [ ! -d "$mnt" ]; then
    diskutil mount "${dev}s2" >/dev/null 2>&1 || diskutil mount "${dev}s1" >/dev/null 2>&1
  fi
  cp -R "$src_dir/." "$mnt/"
  sync
  hdiutil detach "$dev" >/dev/null
}

cp -R "$WORK/qc8350-drivers" "$WORK/media/qc8350-drivers"
make_fat32_gpt "$WORK/winpe.img" 3500 "WINPE" "$WORK/media"

rm -rf "$WORK/swm-stage"
mkdir -p "$WORK/swm-stage"
mv "$WORK"/install*.swm "$WORK/swm-stage/"
make_fat32_gpt "$WORK/install-src.img" 7000 "WINSRC" "$WORK/swm-stage"

echo "== [6/6] Creating 32 GiB 4K-sector target disk (odin-win11.img) & booting Windows PE in QEMU HVF =="
rm -f "$WORK/odin-win11.img" "$WORK/efivars.fd"
truncate -s 32G "$WORK/odin-win11.img"
cp "$QEMU_VARS_SRC" "$WORK/efivars.fd"

qemu-system-aarch64 \
  -M virt,highmem=on \
  -accel hvf \
  -cpu host \
  -smp 4 \
  -m 4096 \
  -drive if=pflash,format=raw,readonly=on,file="$QEMU_CODE" \
  -drive if=pflash,format=raw,file="$WORK/efivars.fd" \
  -device nvme,id=nvme0,serial=WINPE0 \
  -drive if=none,id=d0,format=raw,file="$WORK/winpe.img" \
  -device nvme-ns,drive=d0,bus=nvme0,bootindex=1 \
  -device nvme,id=nvme1,serial=WINSRC1 \
  -drive if=none,id=d1,format=raw,file="$WORK/install-src.img" \
  -device nvme-ns,drive=d1,bus=nvme1 \
  -device nvme,id=nvme2,serial=ODIN2 \
  -drive if=none,id=d2,format=raw,file="$WORK/odin-win11.img" \
  -device nvme-ns,drive=d2,bus=nvme2,logical_block_size=4096,physical_block_size=4096 \
  -device ramfb \
  -display none \
  -serial file:"$WORK/qemu-serial.log"

echo "== QEMU exited! Inspecting deploy.log from S:\ (ESP) =="
DEV=$(hdiutil attach -imagekey diskimage-class=CRawDiskImage -nomount "$WORK/odin-win11.img" | awk '{print $1}' | head -n 1)
diskutil list "$DEV" || true
hdiutil detach "$DEV" >/dev/null || true
ls -lh "$WORK/odin-win11.img"
