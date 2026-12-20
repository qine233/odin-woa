#!/usr/bin/env bash
set -euo pipefail
WDK=/tmp/wdk/wdk/c/Include/10.0.26100.0
SDK=/tmp/wdk/sdkcpp/c/Include/10.0.26100.0
LIBS=/tmp/wdk/wdk/c/Lib/10.0.26100.0/km/ARM64
SRC="$(cd "$(dirname "$0")" && pwd)"
OUT="$SRC/out"
mkdir -p "$OUT"
rm -f "$OUT"/odinwdfreg.sys "$OUT"/wdfreg*.obj "$OUT"/wdfreg.sys
v=1.35
inc="/tmp/wdk/wdk/c/Include/wdf/kmdf/$v"
lib="/tmp/wdk/wdk/c/Lib/wdf/kmdf/ARM64/$v"
clang -target aarch64-pc-windows-msvc -ffreestanding -fno-stack-protector -fno-builtin \
  -fms-extensions -fms-compatibility -Wno-invalid-token-paste -Wno-nonportable-include-path \
  -DNT=1 -D_KERNEL_MODE=1 -D_M_ARM64=1 -D_ARM64_=1 -DARM64=1 -D_WIN64=1 \
  -I"$WDK"/km/crt -I"$WDK"/km -I"$WDK"/shared -I"$SDK"/ucrt -I"$SDK"/shared \
  -I"$inc" \
  -c "$SRC/wdfreg.c" -o "$OUT/wdfreg.obj"
lld-link /machine:arm64 /subsystem:native /driver /entry:FxDriverEntry /nodefaultlib /debug:none \
  /out:"$OUT/wdfreg.sys" "$OUT/wdfreg.obj" \
  /libpath:"$LIBS" /libpath:"$lib" ntoskrnl.lib wdfdriverentry.lib wdfldr.lib bufferoverflowfastfailk.lib cfg_support_v1.lib
osslsigncode sign -certs "$SRC/odin_cert.pem" -key "$SRC/odin_key.pem" -h sha2 -ph \
  -n "odin kmdf reg probe" -in "$OUT/wdfreg.sys" -out "$OUT/odinwdfreg.sys" >/dev/null
ls -l "$OUT/odinwdfreg.sys"
