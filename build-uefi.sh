#!/usr/bin/env bash
set -euo pipefail

TARGET="${1:-DEBUG}"
DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT="${UNIXNU_ODIN_ROOT:-$DIR/../unixnu-odin}"
WOA_OUT="${WOA_OUT:-$DIR/out}"
MU="$ROOT/Mu-Silicium"
BASECORE="$ROOT/UniXNU/out/feeds/mu_basecore-8f10084c"
CONF="$ROOT/UniXNU/out/odin/ipados-17.7.11-21H461/odin/edk2-conf"
TOOLCHAIN="$ROOT/UniXNU/out/odin/ipados-17.7.11-21H461/odin/toolchain"
DTB="$ROOT/UniXNU-odin/facts/live.dtb"

mkdir -p "$WOA_OUT"

export PATH="$ROOT/.pybin:$TOOLCHAIN:$BASECORE/BaseTools/BinWrappers/PosixLike:/opt/homebrew/opt/llvm/bin:/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin"
export WORKSPACE="$MU"
export EDK_TOOLS_PATH="$BASECORE/BaseTools"
export CONF_PATH="$CONF"
export PYTHON_COMMAND="python3"
export CLANG_BIN="$TOOLCHAIN/"
export PACKAGES_PATH="$MU:$MU/Platforms/Xiaomi:$BASECORE:$MU/Common/Mu:$MU/Common/Mu_OEM_Sample:$MU/Silicon/Qualcomm:$MU/Silicon/Silicium:$MU/Silicium-ACPI:$MU/Silicium-ACPI/Platforms/Xiaomi:$MU/Silicium-ACPI/Silicon/Qualcomm"

echo "== [1/3] Building BootShim (FD_BASE=0x9FD00000, FD_SIZE=0x200000) =="
clang --target=aarch64-linux-gnu -c "$MU/BootShim/BootShim.S" -o "$WOA_OUT/BootShim.elf" \
  -DREQUIRES_KERNEL_HEADER=1 -DFD_BASE=0x9fd00000 -DFD_SIZE=0x200000
llvm-objcopy -O binary "$WOA_OUT/BootShim.elf" "$WOA_OUT/BootShim.bin"

echo "== [2/3] Building Mu-Silicium odinPkg ($TARGET, CLANGPDB) =="
cd "$MU"
build \
  -p "Platforms/Xiaomi/odinPkg/odin.dsc" \
  -a AARCH64 \
  -t CLANGPDB \
  -b "$TARGET" \
  -n "$(sysctl -n hw.ncpu)" \
  -D TARGET="$TARGET" \
  -D ENABLE_SECUREBOOT=0 \
  -D FD_BASE=0x9fd00000 \
  -D FD_SIZE=0x200000 \
  -D FD_BLOCKS=0x200 \
  -D DEVICE_MODEL=0

FD="$MU/Build/odinPkg/${TARGET}_CLANGPDB/FV/SILICIUM_UEFI.fd"
echo "== [3/3] Packing Android boot image ($WOA_OUT/uefi-odin-woa-${TARGET}.img) =="
cat "$WOA_OUT/BootShim.bin" "$FD" > "$WOA_OUT/uefi-raw.bin"
gzip -9 -c "$WOA_OUT/uefi-raw.bin" > "$WOA_OUT/uefi-raw.bin.gz"
cat "$WOA_OUT/uefi-raw.bin.gz" "$DTB" > "$WOA_OUT/kernel-dtb.bin"

# Empty ramdisk
: > "$WOA_OUT/empty-ramdisk"

python3 "$MU/Resources/Scripts/mkbootimg.py" \
  --kernel "$WOA_OUT/kernel-dtb.bin" \
  --ramdisk "$WOA_OUT/empty-ramdisk" \
  --base 0x00000000 \
  --kernel_offset 0x00008000 \
  --ramdisk_offset 0x01000000 \
  --tags_offset 0x00000100 \
  --pagesize 4096 \
  --header_version 1 \
  --cmdline "console=ttyMSM0,115200n8" \
  -o "$WOA_OUT/uefi-odin-woa-${TARGET}.img"

ls -lh "$FD" "$WOA_OUT/uefi-odin-woa-${TARGET}.img"
echo "== DONE: $WOA_OUT/uefi-odin-woa-${TARGET}.img =="
