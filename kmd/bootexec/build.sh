#!/usr/bin/env bash
# Build odinboot.exe: a native (BootExecute) ARM64 loader lab.
# No CRT. Imports resolved through an import library generated from ntdll.def,
# so nothing but the export names is needed.
set -euo pipefail
SRC="$(cd "$(dirname "$0")" && pwd)"
OUT="$SRC/out"
mkdir -p "$OUT"

CFLAGS=(-w -target aarch64-pc-windows-msvc -ffreestanding -fno-stack-protector
        -fno-builtin -mno-stack-arg-probe -fno-exceptions -fno-rtti
        -fms-extensions -fms-compatibility -DNT=1 -D_WIN64=1 -DARM64=1 -D_ARM64_=1)

if [ ! -f "$OUT/ntdll.lib" ]; then
    echo "  DEFLIB ntdll.lib"
    /opt/homebrew/bin/lld-link /lib /def:"$SRC/ntdll.def" /machine:ARM64 \
        /out:"$OUT/ntdll.lib" >/dev/null
fi

echo "  CC   odinboot.c"
clang "${CFLAGS[@]}" -c "$SRC/odinboot.c" -o "$OUT/odinboot.obj"

echo "  LINK"
/opt/homebrew/bin/lld-link \
    /MACHINE:ARM64 \
    /SUBSYSTEM:NATIVE,10.00 \
    /VERSION:10.0 \
    /BASE:0x140000000 \
    /DYNAMICBASE \
    /FIXED:NO \
    /RELEASE \
    /OPT:NOREF \
    /NODEFAULTLIB \
    /DEBUG:NONE \
    /ENTRY:NtProcessStartup \
    /OUT:"$OUT/odinboot.exe" \
    "$OUT/odinboot.obj" \
    "$OUT/ntdll.lib"

ls -l "$OUT/odinboot.exe"
