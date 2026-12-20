#!/usr/bin/env bash
# Build + test-sign the IAT-hook build of dxpatch (qcdx memory-API tracer).
# Output: odgpu.sys  (signed; keep as the backup name)
set -euo pipefail
WDK=/tmp/wdk/wdk/c/Include/10.0.26100.0
SDK=/tmp/wdk/sdkcpp/c/Include/10.0.26100.0
LIBS=/tmp/wdk/wdk/c/Lib/10.0.26100.0/km/ARM64
SRC="$(cd "$(dirname "$0")" && pwd)"

rm -f "$SRC/odgpu.obj" "$SRC/odgpu_unsigned.sys" "$SRC/odgpu.sys"

clang -target aarch64-pc-windows-msvc -ffreestanding -fno-stack-protector -fno-builtin \
  -fms-extensions -fms-compatibility -Wno-invalid-token-paste -Wno-nonportable-include-path \
  -DNT=1 -D_KERNEL_MODE=1 -D_M_ARM64=1 -D_ARM64_=1 -DARM64=1 -D_WIN64=1 \
  -I"$WDK"/km/crt -I"$WDK"/km -I"$WDK"/shared -I"$SDK"/ucrt -I"$SDK"/shared \
  -c "$SRC/odgpu.c" -o "$SRC/odgpu.obj"

lld-link /machine:arm64 /subsystem:native /driver /entry:DriverEntry /nodefaultlib /debug:none \
  /out:"$SRC/odgpu_unsigned.sys" "$SRC/odgpu.obj" /libpath:"$LIBS" ntoskrnl.lib wdm.lib

osslsigncode sign -certs "$SRC/../pepprobe/odin_cert.pem" -key "$SRC/../pepprobe/odin_key.pem" \
  -h sha2 -ph -n "odin odgpu" -in "$SRC/odgpu_unsigned.sys" -out "$SRC/odgpu.sys" >/dev/null

ls -l "$SRC/odgpu.sys"
