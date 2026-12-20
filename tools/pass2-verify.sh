#!/usr/bin/env bash
# pass2-verify.sh - boot the deployed 26300 disk again and take real screenshots
# to see whether OOBE finished.  Fresh NVRAM so BDS enumerates the disk itself.
set -uo pipefail
export PATH="/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin"
cd "$(dirname "$0")/.."
WORK=win25-work
OUT="$WORK/p2"
QEMU=/opt/homebrew/bin/qemu-system-aarch64
QEMU_CODE=/opt/homebrew/share/qemu/edk2-aarch64-code.fd
QEMU_VARS_SRC=/opt/homebrew/share/qemu/edk2-arm-vars.fd
MON=4561
mkdir -p "$OUT"; rm -f "$OUT"/*.ppm "$OUT"/*.png

cp "$QEMU_VARS_SRC" "$WORK/efivars-v.fd"
$QEMU -M virt,highmem=on -accel hvf -cpu host -smp 4 -m 4096 \
  -drive if=pflash,format=raw,readonly=on,file="$QEMU_CODE" \
  -drive if=pflash,format=raw,file="$WORK/efivars-v.fd" \
  -device nvme,id=nvme2,serial=ODIN2 \
  -drive if=none,id=d2,format=raw,file="$WORK/odin-win25.img" \
  -device nvme-ns,drive=d2,bus=nvme2,bootindex=1 \
  -device ramfb -display none \
  -monitor telnet:127.0.0.1:$MON,server,nowait \
  -serial file:"$WORK/p2-serial.log" &
QPID=$!
echo "qemu=$QPID start=$(date +%H:%M:%S)"

for n in $(seq -f "%02g" 1 12); do
  sleep 20
  printf 'screendump %s/%s.ppm\n' "$PWD/$OUT" "$n" | nc -w2 127.0.0.1 $MON >/dev/null 2>&1
  echo "  shot $n rc=$? $(date +%H:%M:%S) $(ls -1 "$OUT" | wc -l | tr -d ' ') files" >> "$WORK/p2.log"
done

kill $QPID 2>/dev/null
wait $QPID 2>/dev/null
echo "stopped $(date +%H:%M:%S)"
for f in "$OUT"/*.ppm; do [ -f "$f" ] && python3 tools/ppm2png.py "$f" "${f%.ppm}.png" >/dev/null 2>&1; done
ls -l "$OUT"/*.png 2>/dev/null | tail -12
echo P2_VERIFY_DONE
