#!/bin/bash
# Build q2qvkprobe.exe (ARM64, no CRT) for odin.
set -e
cd "$(dirname "$0")"
SDK=/tmp/winsdk-arm64
LLVM=/opt/homebrew/opt/llvm/bin
OUT=q2qvkprobe.exe

$LLVM/clang-cl \
  --target=aarch64-pc-windows-msvc \
  -imsvc "$SDK/sdk/include/ucrt" \
  -imsvc "$SDK/sdk/include/um" \
  -imsvc "$SDK/sdk/include/shared" \
  -imsvc "$SDK/crt/include" \
  -O1 -GS- -Gs9999999 -Zl  \
  /c vkprobe.c /Fo:q2qvkprobe.obj

/opt/homebrew/bin/lld-link \
  /MACHINE:ARM64 /subsystem:console /entry:main /nodefaultlib \
  /out:$OUT q2qvkprobe.obj \
  /libpath:"$SDK/sdk/lib/um/aarch64" \
  /libpath:"$SDK/sdk/lib/ucrt/aarch64" \
  /libpath:"$SDK/crt/lib/aarch64" \
  $SDK/sdk/lib/um/aarch64/kernel32.lib

$LLVM/llvm-objdump -p $OUT | grep -E "file format|DLL Name|vma:.*main" | head -20
ls -l $OUT
md5 $OUT
