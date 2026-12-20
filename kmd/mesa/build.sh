#!/usr/bin/env bash
# Build glprobe2.exe for Windows ARM64 without any SDK import libraries:
# lld-link /lib turns *.def into local import libs, and the exe is linked
# /nodefaultlib with /entry:main (no CRT).
set -euo pipefail
SRC="$(cd "$(dirname "$0")" && pwd)"
LLVM=/opt/homebrew/opt/llvm/bin
LLD="$(command -v lld-link || echo /opt/homebrew/opt/llvm/bin/lld-link)"

rm -f "$SRC/glprobe.obj" "$SRC"/*.lib "$SRC/glprobe.exe"

for d in kernel32 user32 gdi32; do
  "$LLD" /lib /def:"$SRC/$d.def" /machine:arm64 /out:"$SRC/$d.lib" >/dev/null
done

"$LLVM/clang" -target aarch64-pc-windows-msvc -ffreestanding -fno-builtin \
  -fno-stack-protector -fno-exceptions -fno-rtti -O2 \
  -fms-extensions -fms-compatibility -Wno-invalid-token-paste \
  -D_WIN64=1 -D_ARM64_=1 -DARM64=1 \
  -c "$SRC/glprobe2.c" -o "$SRC/glprobe.obj"

"$LLD" /machine:arm64 /subsystem:console /entry:main /nodefaultlib /debug:none \
  /out:"$SRC/glprobe.exe" "$SRC/glprobe.obj" \
  "$SRC/kernel32.lib" "$SRC/user32.lib" "$SRC/gdi32.lib"

ls -l "$SRC/glprobe.exe"
"$LLVM/llvm-objdump" -p "$SRC/glprobe.exe" | grep -E 'DLL Name' | head -8
