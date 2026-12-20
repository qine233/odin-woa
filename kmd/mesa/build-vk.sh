#!/usr/bin/env bash
# Build vkprobe.exe for Windows ARM64 (same freestanding recipe as build.sh).
set -euo pipefail
SRC="$(cd "$(dirname "$0")" && pwd)"
LLVM=/opt/homebrew/opt/llvm/bin
LLD="$(command -v lld-link || echo /opt/homebrew/opt/llvm/bin/lld-link)"

for d in kernel32 user32 gdi32; do
  [ -f "$SRC/$d.lib" ] || "$LLD" /lib /def:"$SRC/$d.def" /machine:arm64 /out:"$SRC/$d.lib" >/dev/null
done

"$LLVM/clang" -target aarch64-pc-windows-msvc -ffreestanding -fno-builtin \
  -fno-stack-protector -fno-exceptions -fno-rtti -O2 \
  -fms-extensions -fms-compatibility -Wno-invalid-token-paste \
  -D_WIN64=1 -D_ARM64_=1 -DARM64=1 \
  -c "$SRC/vkprobe.c" -o "$SRC/vkprobe.obj"

"$LLD" /machine:arm64 /subsystem:console /entry:main /nodefaultlib /debug:none \
  /out:"$SRC/vkprobe.exe" "$SRC/vkprobe.obj" \
  "$SRC/kernel32.lib" "$SRC/user32.lib" "$SRC/gdi32.lib"

ls -l "$SRC/vkprobe.exe"
"$LLVM/llvm-objdump" -p "$SRC/vkprobe.exe" | grep -E 'DLL Name' | head -8
