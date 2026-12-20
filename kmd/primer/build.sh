#!/usr/bin/env bash
# Build + test-sign the trivial KM stub (proves compile -> sign -> load).
set -euo pipefail
WDK=/tmp/wdk/wdk/c/Include/10.0.26100.0
SDK=/tmp/wdk/sdkcpp/c/Include/10.0.26100.0
LIBS=/tmp/wdk/wdk/c/Lib/10.0.26100.0/km/ARM64
SRC="$(cd "$(dirname "$0")" && pwd)"

rm -f "$SRC/odinprimer.obj" "$SRC/odinprimer.sys" "$SRC/odinodinprimer.sys"

clang -target aarch64-pc-windows-msvc -ffreestanding -fno-stack-protector -fno-builtin \
  -fms-extensions -fms-compatibility -Wno-invalid-token-paste -Wno-nonportable-include-path \
  -DNT=1 -D_KERNEL_MODE=1 -D_M_ARM64=1 -D_ARM64_=1 -DARM64=1 -D_WIN64=1 ${EXTRA_D:-} \
  -I"$WDK"/km/crt -I"$WDK"/km -I"$WDK"/shared -I"$SDK"/ucrt -I"$SDK"/shared \
  -c "$SRC/odinprimer.c" -o "$SRC/odinprimer.obj"

lld-link /machine:arm64 /subsystem:native /driver /entry:DriverEntry /nodefaultlib /debug:none \
  /out:"$SRC/odinprimer.sys" "$SRC/odinprimer.obj" /libpath:"$LIBS" ntoskrnl.lib wdm.lib

osslsigncode sign -certs "$SRC/odin_cert.pem" -key "$SRC/odin_key.pem" -h sha2 -ph \
  -n "odin odinprimer driver" -in "$SRC/odinprimer.sys" -out "$SRC/odinodinprimer.sys" >/dev/null

ls -l "$SRC/odinodinprimer.sys"
/opt/homebrew/opt/llvm/bin/llvm-objdump -h "$SRC/odinodinprimer.sys" | grep -E "^ *[0-9]"
