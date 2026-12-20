#!/usr/bin/env bash
set -euo pipefail
SRC="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$SRC/../.." && pwd)"
LLVM=/opt/homebrew/opt/llvm/bin

cd "$SRC"
rm -f odinrpmh.obj odinrpmh.sys odinrpmh.signed.sys ntoskrnl.lib

"$LLVM/llvm-dlltool" -m arm64 -d ntoskrnl.def -l ntoskrnl.lib

"$LLVM/clang" --target=aarch64-pc-windows-msvc \
  -ffreestanding -fno-stack-protector -fno-builtin -mno-stack-arg-probe -funwind-tables \
  -O2 -Wall -Wextra -Wno-unused-parameter \
  -I"$ROOT/odintouch" \
  -c odinrpmh.c -o odinrpmh.obj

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
  /OUT:odinrpmh.sys \
  odinrpmh.obj ntoskrnl.lib

python3 -c '
import struct
data = bytearray(open("odinrpmh.sys", "rb").read())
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
open("odinrpmh.sys", "wb").write(data)
'

/opt/homebrew/bin/osslsigncode sign -certs "$ROOT/pki/chain.pem" -key "$ROOT/pki/leaf.key" -h sha256 \
  -n "odin rpmh vote probe" -in odinrpmh.sys -out odinrpmh.signed.sys >/dev/null

ls -lh odinrpmh.signed.sys
"$LLVM/llvm-objdump" -h odinrpmh.signed.sys | grep -E "^ *[0-9]"
"$LLVM/llvm-objdump" -p odinrpmh.signed.sys | grep -E "DLL Name|IoCreateDevice|IoCreateSymbolicLink|IofCompleteRequest|MmMapIoSpaceEx|KeStallExecutionProcessor" | head -15
