#!/usr/bin/env bash
# Build the KMDOD (kernel-mode display-only) sample for WoA ARM64 using the
# exact PE/linker/signing recipe proven by odintouch.sys on this device.
set -euo pipefail

WDK=/tmp/wdk/wdk/c/Include/10.0.26100.0
SDK=/tmp/wdk/sdkcpp/c/Include/10.0.26100.0
LIBS=/tmp/wdk/wdk/c/Lib/10.0.26100.0/km/ARM64

SRC="$(cd "$(dirname "$0")" && pwd)"
SAMPLES="$SRC/../wds/video/KMDOD"
OUT="$SRC/out"
CERT="$SRC/../../odintouch/testcert.pem"
KEY="$SRC/../../odintouch/testkey.pem"

mkdir -p "$OUT"
rm -f "$OUT"/*.obj "$OUT"/*.sys

CFLAGS=(-w -target aarch64-pc-windows-msvc -ffreestanding -fno-stack-protector -fno-builtin
        -mno-stack-arg-probe -funwind-tables
        -fno-exceptions -fno-rtti -fms-extensions -fms-compatibility
        -Wno-invalid-token-paste -Wno-nonportable-include-path
        -DNT=1 -D_KERNEL_MODE=1 -DM_ARM64=1 -D_ARM64_=1 -DARM64=1 -D_WIN64=1
        -I"$WDK"/km -I"$WDK"/km/crt -I"$WDK"/shared -I"$SDK"/um -I"$SDK"/shared -I"$SDK"/ucrt)

for f in bdd bdd_ddi bdd_dmm bdd_util bltfuncs blthw memory odintrack odin_backlight odin_gpuladder odin_pep; do
    echo "  CC  $f.cxx"
    clang++ "${CFLAGS[@]}" -c "$SAMPLES/$f.cxx" -o "$OUT/$f.obj"
done
echo "  CC  secstub.c"
clang "${CFLAGS[@]}" -c "$SRC/secstub.c" -o "$OUT/secstub.obj"

echo "  LINK"
/opt/homebrew/bin/lld-link \
    /MACHINE:ARM64 \
    /SUBSYSTEM:NATIVE,10.00 \
    /VERSION:10.0 \
    /DRIVER \
    /BASE:0x1C0000000 \
    /TSAWARE:NO \
    /DYNAMICBASE \
    /FIXED:NO \
    /RELEASE \
    /OPT:NOREF \
    /NODEFAULTLIB \
    /DEBUG:NONE \
    /ENTRY:DriverEntry \
    /OUT:"$OUT/SampleDisplay.sys" \
    "$OUT"/*.obj \
    /LIBPATH:"$LIBS" displib.lib ntoskrnl.lib hal.lib

# Mark non-pageable sections as IMAGE_SCN_MEM_NOT_PAGED (0x08000000), matching odintouch/build.sh
python3 - "$OUT/SampleDisplay.sys" <<'PY'
import struct, sys
p = sys.argv[1]
data = bytearray(open(p, "rb").read())
pe = struct.unpack_from("<I", data, 0x3c)[0]
nsec = struct.unpack_from("<H", data, pe + 6)[0]
opt = struct.unpack_from("<H", data, pe + 20)[0]
sec_off = pe + 24 + opt
for i in range(nsec):
    o = sec_off + i * 40
    name = data[o:o+8].rstrip(b"\x00").decode(errors="replace")
    if name in (".text", ".rdata", ".data", ".pdata", "INIT"):
        ch = struct.unpack_from("<I", data, o + 36)[0]
        struct.pack_into("<I", data, o + 36, ch | 0x08000000)
open(p, "wb").write(data)
PY

echo "  SIGN"
/opt/homebrew/bin/osslsigncode sign \
    -certs "$CERT" -key "$KEY" -h sha256 \
    -in "$OUT/SampleDisplay.sys" -out "$OUT/odinKmdod.sys" >/dev/null

ls -lh "$OUT/odinKmdod.sys"
