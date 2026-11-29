#!/usr/bin/env bash
set -euo pipefail
DIR="$(cd "$(dirname "$0")" && pwd)"
LLVM="${LLVM:-/opt/homebrew/opt/llvm/bin}"
UNIXNU_ODIN_ROOT="${UNIXNU_ODIN_ROOT:-$DIR/../../unixnu-odin}"
SRC_PKG="${SRC_PKG:-$UNIXNU_ODIN_ROOT/UniXNU-odin/package}"
SRC_SPI="${SRC_SPI:-$UNIXNU_ODIN_ROOT/UniXNU/drivers/QcomGeniSpi}"

cd "$DIR"
"$LLVM/llvm-dlltool" -m arm64 -d ntoskrnl.def -l ntoskrnl.lib
"$LLVM/llvm-dlltool" -m arm64 -d hidclass.def -l hidclass.lib

CFLAGS=(
  --target=aarch64-pc-windows-msvc
  -ffreestanding -fno-stack-protector -fno-builtin -mno-stack-arg-probe -funwind-tables
  -O2 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-unused-const-variable
  -I"$DIR" -I"$SRC_PKG" -I"$SRC_SPI"
)

"$LLVM/clang" "${CFLAGS[@]}" -c odintouch.c -o odintouch.obj
"$LLVM/clang" "${CFLAGS[@]}" -c "$SRC_PKG/OdinClocks.c" -o OdinClocks.obj
"$LLVM/clang" "${CFLAGS[@]}" -c "$SRC_PKG/OdinTouchBus.c" -o OdinTouchBus.obj
"$LLVM/clang" "${CFLAGS[@]}" -c "$SRC_PKG/FtsProtocol.c" -o FtsProtocol.obj
"$LLVM/clang" "${CFLAGS[@]}" -c "$SRC_SPI/GeniSpi.c" -o GeniSpi.obj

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
  /ENTRY:DriverEntry \
  /OUT:odintouch.sys \
  odintouch.obj OdinClocks.obj OdinTouchBus.obj FtsProtocol.obj GeniSpi.obj \
  ntoskrnl.lib hidclass.lib

python3 -c '
import struct
data = bytearray(open("odintouch.sys", "rb").read())
pe = struct.unpack_from("<I", data, 0x3c)[0]
nsec = struct.unpack_from("<H", data, pe + 6)[0]
opt = struct.unpack_from("<H", data, pe + 20)[0]
sec_off = pe + 24 + opt
for i in range(nsec):
    o = sec_off + i * 40
    name = data[o:o+8].rstrip(b"\x00").decode()
    if name in (".text", ".rdata", ".data", ".pdata"):
        ch = struct.unpack_from("<I", data, o + 36)[0]
        struct.pack_into("<I", data, o + 36, ch | 0x08000000)
open("odintouch.sys", "wb").write(data)
'
rm -f odintouch.signed.sys
/opt/homebrew/bin/osslsigncode sign -certs testcert.pem -key testkey.pem -h sha256 -in odintouch.sys -out odintouch.signed.sys

ls -lh odintouch.sys
objdump -p odintouch.sys | grep -E "DLL Name|Subsystem|Entry|HidRegisterMinidriver|MmMapIoSpaceEx" | head -n 25
