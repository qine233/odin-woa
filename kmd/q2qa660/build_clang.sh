#!/usr/bin/env bash
# build_clang.sh - build Q2qA660Pnp.sys (WDDM miniport for A660) with clang/lld on macOS.
#
# The upstream build.cmd uses MSVC.  Two differences matter:
#   * clang has no ARM64 SEH, so the four __try/__except probes are compiled out
#     by ODIN_NO_SEH (see patches in the .inc files);
#   * /GS is off (-fno-stack-protector), so we link straight at DriverEntry
#     instead of the GsDriverEntry stub.
set -uo pipefail
WDK=${WDK:-/tmp/wdk/wdk/c/Include/10.0.26100.0}
SDK=${SDK:-/tmp/wdk/sdkcpp/c/Include/10.0.26100.0}
LIBS=${LIBS:-/tmp/wdk/wdk/c/Lib/10.0.26100.0/km/ARM64}
SRC="$(cd "$(dirname "$0")" && pwd)"
OUT="$SRC/out"
mkdir -p "$OUT"

UNITS="q2q_a660_gpu_cp_wddm136port_h4r6cv2 q2q_gmu_nc_memory q2q_a660_hfi_memory \
       q2q_a660_tcm_load q2q_a660_gmu_fw q2q_a660_gmu_start_guard q2q_a660_hfi \
       q2q_a660_hfi_v2 q2q_gpu_bo_live_range"

CFLAGS=(-target aarch64-pc-windows-msvc -ffreestanding -fno-stack-protector -fno-builtin
        -fms-extensions -fms-compatibility -Wno-invalid-token-paste -Wno-nonportable-include-path
        -Wno-unknown-pragmas -Wno-#warnings -Wno-macro-redefined -Wno-pragma-pack
        -std=gnu11 -O1 -g0
        -DNT=1 -D_KERNEL_MODE=1 -D_M_ARM64=1 -D_ARM64_=1 -DARM64=1 -D_WIN64=1 -DODIN_NO_SEH=1
        ${EXTRA_D:-}
        -I. -I"$WDK"/km -I"$WDK"/km/crt -I"$WDK"/shared -I"$SDK"/ucrt -I"$SDK"/shared)

fail=0
for u in $UNITS; do
    printf '== %s\n' "$u"
    clang "${CFLAGS[@]}" -c "$SRC/$u.c" -o "$OUT/$u.obj" 2> "$OUT/$u.err"
    rc=$?
    n=$(grep -c "error:" "$OUT/$u.err" 2>/dev/null || echo 0)
    printf '   rc=%d errors=%s\n' "$rc" "$n"
    if [ "$rc" -ne 0 ]; then
        grep "error:" "$OUT/$u.err" | head -8 | sed 's/^/   /'
        fail=1
    fi
done
[ "$fail" -ne 0 ] && { echo "!! compile failed"; exit 1; }

lld-link /machine:arm64 /subsystem:native /driver /entry:DriverEntry /nodefaultlib /debug:none /dynamicbase /nxcompat /integritycheck /tsaware:no /base:0x140000000 \
    /out:"$OUT/Q2qA660Pnp.sys" "$OUT"/q2q_*.obj /libpath:"$LIBS" \
    ntoskrnl.lib hal.lib displib.lib bufferoverflowfastfailk.lib libcntpr.lib cng.lib 2> "$OUT/link.err"
rc=$?
[ "$rc" -ne 0 ] && { echo "!! link failed"; grep -v "^$" "$OUT/link.err" | head -20; exit 1; }

ls -l "$OUT/Q2qA660Pnp.sys"
md5 -q "$OUT/Q2qA660Pnp.sys"
