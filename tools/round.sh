#!/usr/bin/env bash
# round.sh - one unattended round against the phone's Windows install.
#
#   round.sh push <file.cmd> [...]   copy payloads into the ESP mailbox
#   round.sh fire                    boot UEFI -> Windows, wait for the phone to
#                                    come back to recovery by itself
#   round.sh pull                    mount win read-only, copy the logs to
#                                    out/rounds/<stamp>/
#   round.sh run  <file.cmd> [...]   push + fire + pull in one go
#   round.sh state                   where is the phone
#
# Why the ESP mailbox: the payload's entry point (C:\OdinStage.cmd, driven by
# Winlogon\Userinit) drains S:\OdinQueue\* on every boot, so the host never has
# to write to the NTFS volume - which refuses to mount read-write as soon as a
# bugcheck leaves it dirty.  The ESP is FAT32 and always writable.
set -uo pipefail
cd "$(dirname "$0")/.."

SER=${ANDROID_SERIAL:?set ANDROID_SERIAL}
UEFI="${UEFI:-out/uefi-odin-woa-WIFI-VENUS57.img}"
ESP_MNT=/mnt/esp
WIN_MNT=/mnt/win
BOOT_TIMEOUT="${BOOT_TIMEOUT:-1500}"    # seconds to wait for the phone to return
STAMP=$(date +%Y%m%d-%H%M%S)
OUT="out/rounds/$STAMP"

say()  { printf '\n\033[1m== %s\033[0m\n' "$*"; }
warn() { printf '\033[33m!! %s\033[0m\n' "$*"; }

phone_state() {
  if fastboot devices 2>/dev/null | grep -q "$SER"; then echo fastboot; return; fi
  local d
  d=$(adb devices 2>/dev/null | awk -v s="$SER" '$1==s {print $2}')
  case "${d:-}" in recovery|device|sideload) echo "$d" ;; *) echo none ;; esac
}

wait_state() {   # wait_state <target> <secs>
  local want=$1 secs=${2:-120} i=0
  while [ $i -lt "$secs" ]; do
    [ "$(phone_state)" = "$want" ] && return 0
    sleep 1; i=$((i+1))
  done
  return 1
}

mount_esp() {
  adb -s $SER shell "mkdir -p $ESP_MNT
    grep -q ' $ESP_MNT ' /proc/mounts || mount -t vfat /dev/block/by-name/esp $ESP_MNT
    grep ' $ESP_MNT ' /proc/mounts || exit 1
    mkdir -p $ESP_MNT/OdinQueue"
}

cmd_push() {
  say "push to ESP mailbox"
  [ $# -gt 0 ] || { warn "no files given"; return 1; }
  mount_esp || { warn "cannot mount ESP"; return 1; }
  local f
  for f in "$@"; do
    [ -f "$f" ] || { warn "missing $f"; return 1; }
    adb -s $SER push "$f" "$ESP_MNT/OdinQueue/$(basename "$f")" | tail -1
  done
  adb -s $SER shell "sync; ls -l $ESP_MNT/OdinQueue/"
  adb -s $SER shell "umount $ESP_MNT; sleep 1; grep ' $ESP_MNT ' /proc/mounts || echo ESP_UNMOUNTED"
}

cmd_fire() {
  say "fire"
  local st; st=$(phone_state)
  case "$st" in
    recovery|device)
      adb -s $SER reboot bootloader || { warn "reboot bootloader failed"; return 1; }
      wait_state fastboot 90 || { warn "no fastboot"; return 1; } ;;
    fastboot) : ;;
    *) warn "cannot fire from state=$st"; return 1 ;;
  esac
  echo "   $(date +%H:%M:%S) fastboot up"
  fastboot -s $SER set_active a >/dev/null 2>&1
  fastboot -s $SER boot "$UEFI" 2>&1 | tail -2

  # "fastboot boot" returns while the bootloader is still the enumerated USB
  # device; it drops off the bus a second or two later when the kernel image
  # actually starts.  Polling immediately therefore always reads "fastboot" and
  # looks like a failure.  Phase 1 waits for it to disappear.
  echo "   $(date +%H:%M:%S) boot sent; waiting for bootloader handover"
  local gone=0
  for i in $(seq 1 120); do
    [ "$(phone_state)" = fastboot ] || { gone=1; break; }
    sleep 1
  done
  if [ $gone -eq 0 ]; then
    warn "bootloader never handed over (still enumerated as fastboot)"
    return 1
  fi
  echo "   $(date +%H:%M:%S) handed over; waiting up to ${BOOT_TIMEOUT}s for recovery"

  # Phase 2: Windows runs with no USB at all (no QC USB driver staged yet), so
  # the only reliable end-of-round signal is the phone reappearing in recovery.
  for i in $(seq 1 "$BOOT_TIMEOUT"); do
    st=$(phone_state)
    if [ "$st" = recovery ] || [ "$st" = device ]; then
      echo "   $(date +%H:%M:%S) back: $st"; return 0
    fi
    sleep 1
  done
  warn "timed out after ${BOOT_TIMEOUT}s (state=$(phone_state))"
  return 1
}

cmd_pull() {
  say "pull logs"
  mkdir -p "$OUT"
  local st; st=$(phone_state)
  [ "$st" = recovery ] || { warn "need recovery, have $st"; return 1; }
  # try read-write first (clean volume), fall back to read-only (dirty volume)
  adb -s $SER shell "umount $WIN_MNT 2>/dev/null; umount -l $WIN_MNT 2>/dev/null; sleep 1
    mkdir -p $WIN_MNT
    mount.ntfs /dev/block/by-name/win $WIN_MNT >/dev/null 2>&1
    grep -q ' /mnt/win ' /proc/mounts || mount.ntfs -o ro /dev/block/by-name/win $WIN_MNT >/dev/null 2>&1
    grep ' /mnt/win ' /proc/mounts || exit 1"
  adb -s $SER shell "for f in OdinStage.log OdinProblem.txt OdinDevices.txt OdinDisplay.txt OdinStorage.txt OdinDriverQuery.txt OdinDrivers.before.txt OdinDrivers.after.txt; do
      [ -f $WIN_MNT/\$f ] && echo \"\$f \$(stat -c %s $WIN_MNT/\$f)\"; done
    echo '--- queue done ---'; ls $WIN_MNT/OdinQueue/done 2>/dev/null; echo '--- queue ---'; ls $WIN_MNT/OdinQueue 2>/dev/null"
  for f in OdinStage.log OdinProblem.txt OdinDevices.txt OdinDisplay.txt OdinStorage.txt OdinDriverQuery.txt OdinDrivers.before.txt OdinDrivers.after.txt; do
    adb -s $SER pull "$WIN_MNT/$f" "$OUT/$f" >/dev/null 2>&1 && echo "   pulled $f"
  done
  adb -s $SER shell "umount $WIN_MNT 2>/dev/null; sync; grep ' /mnt/win ' /proc/mounts || echo WIN_UNMOUNTED"
  echo "   -> $OUT"
}

cmd_run() {
  local files=("$@")
  cmd_push "${files[@]}" || return 1
  cmd_fire || { cmd_pull; return 1; }
  cmd_pull
}

case "${1:-state}" in
  state) shift; echo "$(phone_state)"; adb devices; fastboot devices ;;
  push)  shift; cmd_push "$@" ;;
  fire)  shift; cmd_fire ;;
  pull)  shift; cmd_pull ;;
  run)   shift; cmd_run "$@" ;;
  *) echo "usage: round.sh {state|push|fire|pull|run} ..."; exit 1 ;;
esac
