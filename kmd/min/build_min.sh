#!/usr/bin/env bash
# Build + test-sign odinmin.sys (tiny "can a driver load at all" probe).
set -euo pipefail
WDK=/tmp/wdk/wdk/c/Include/10.0.26100.0
SDK=/tmp/wdk/sdkcpp/c/Include/10.0.26100.0
LIBS=/tmp/wdk/wdk/c/Lib/10.0.26100.0/km/ARM64
SRC="$(cd "$(dirname "$0")" && pwd)"

rm -f "$SRC/odinmin.obj" "$SRC/odinmin.sys" "$SRC/odinmin.signed.sys"

clang -target aarch64-pc-windows-msvc -ffreestanding -fno-stack-protector -fno-builtin \
  -fms-extensions -fms-compatibility -Wno-invalid-token-paste -Wno-nonportable-include-path \
  -DNT=1 -D_KERNEL_MODE=1 -D_M_ARM64=1 -D_ARM64_=1 -DARM64=1 -D_WIN64=1 \
  -I"$WDK"/km/crt -I"$WDK"/km -I"$WDK"/shared -I"$SDK"/ucrt -I"$SDK"/shared \
  -c "$SRC/odinmin.c" -o "$SRC/odinmin.obj"

lld-link /machine:arm64 /subsystem:native /driver /entry:DriverEntry /nodefaultlib /debug:none \
  /out:"$SRC/odinmin.sys" "$SRC/odinmin.obj" /libpath:"$LIBS" ntoskrnl.lib hal.lib

osslsigncode sign -certs "$SRC/../primer/odin_cert.pem" -key "$SRC/../primer/odin_key.pem" \
  -h sha2 -ph -n "odin min probe" -in "$SRC/odinmin.sys" -out "$SRC/odinmin.signed.sys" >/dev/null

ls -l "$SRC/odinmin.signed.sys"
md5 -q "$SRC/odinmin.signed.sys"
