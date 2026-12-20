#!/usr/bin/env bash
set -euo pipefail
SRC="$(cd "$(dirname "$0")" && pwd)"
LLVM=/opt/homebrew/opt/llvm/bin
LLD="$(command -v lld-link || echo /opt/homebrew/opt/llvm/bin/lld-link)"
rm -f "$SRC"/*.lib
for d in kernel32 user32 gdi32; do
  "$LLD" /lib /def:"$SRC/$d.def" /machine:arm64 /out:"$SRC/$d.lib" >/dev/null
done
"$LLVM/clang" -target aarch64-pc-windows-msvc -ffreestanding -fno-builtin \
  -fno-stack-protector -fno-exceptions -fno-rtti -O2 \
  -fms-extensions -fms-compatibility -Wno-invalid-token-paste \
  -D_WIN64=1 -D_ARM64_=1 -DARM64=1 \
  -c "$SRC/glcore.c" -o "$SRC/glcore.obj"
"$LLD" /machine:arm64 /subsystem:console /entry:main /nodefaultlib /debug:none \
  /out:"$SRC/glcore.exe" "$SRC/glcore.obj" \
  "$SRC/kernel32.lib" "$SRC/user32.lib" "$SRC/gdi32.lib"
ls -l "$SRC/glcore.exe"
"$LLVM/llvm-objdump" -p "$SRC/glcore.exe" | grep -E 'DLL Name' | head -8
