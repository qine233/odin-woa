#!/usr/bin/env bash
# ============================================================================
# autorun.sh - unattended round runner for the odin WoA GPU bringup.
#
#   out/auto/queue/<NN_name>/lab.txt     required: the odinlab script
#   out/auto/queue/<NN_name>/hive.sh     optional: sourced to tweak the hive
#   out/auto/queue/<NN_name>/timeout     optional: waitboot seconds (default 300)
#   out/auto/queue/<NN_name>/skip        optional: if present, item is skipped
#
# Every round leaves the phone back in TWRP by itself:
#   * the lab script's last line must be `bye` (KeBugCheckEx 0xDEAD0003), and
#   * odinlab's own dead-man reboots at ODIN_RETURN_SECS as a backstop.
#
# If a round does not come back, the runner boots TWRP over fastboot, and if
# even that fails it waits instead of giving up, so an overnight batch cannot
# silently die on a transient USB hiccup.
#
#   usage: tools/autorun.sh [queue_dir]
# ============================================================================
set -uo pipefail
cd "$(dirname "$0")/.."
ROOT=$PWD
QUEUE="${1:-out/auto/queue}"
IMG="${UEFI:-out/uefi-odin-woa-G2.img}"
TWRP=${TWRP:-$HOME/Downloads/twrp-3.7.0_11-0-odinx.img}
BASEHIVE=${BASEHIVE:-/tmp/SYS.idle.hive}
SER=${ANDROID_SERIAL:?set ANDROID_SERIAL}
LS='ControlSet001\Services\OdinLab'
LOG=logs/auto/autorun.log

mkdir -p logs/auto

log() { printf '[%s] %s\n' "$(date +%H:%M:%S)" "$*" | tee -a "$LOG"; }

state() {
    if fastboot devices 2>/dev/null | grep -q "$SER"; then echo fastboot; return; fi
    local d
    d=$(adb devices 2>/dev/null | awk -v s="$SER" '$1==s {print $2}')
    case "$d" in recovery|device|sideload) echo "$d";; *) echo none;; esac
}

# ---------------------------------------------------------------- recovery
ensure_recovery() {
    local i s
    for i in $(seq 1 40); do          # up to ~200 s
        s=$(state)
        case "$s" in
            recovery) return 0;;
            fastboot)
                log "  phone in fastboot -> booting TWRP"
                fastboot -s $SER boot "$TWRP" >/dev/null 2>&1
                sleep 20;;
            device) log "  phone in Android -> fastboot reboot recovery"
                adb -s $SER reboot recovery >/dev/null 2>&1; sleep 15;;
            *) sleep 5;;
        esac
    done
    log "  !! could not reach recovery (state=$(state)) - waiting 5 min and retrying"
    sleep 300
    for i in $(seq 1 40); do
        s=$(state)
        case "$s" in
            recovery) return 0;;
            fastboot) fastboot -s $SER boot "$TWRP" >/dev/null 2>&1; sleep 20;;
            *) sleep 5;;
        esac
    done
    log "  !! STILL no recovery - human needed"
    return 1
}

# ---------------------------------------------------------------- one round
run_round() {
    local dir=$1 name t0 to
    name=$(basename "$dir")
    to=$(cat "$dir/timeout" 2>/dev/null || echo 300)
    t0=$(date +%s)
    log "=== $name (timeout ${to}s)"

    ensure_recovery || return 1

    # --- hive
    local H=/tmp/SYS.auto.hive
    cp "$BASEHIVE" "$H" || { log "  !! no base hive"; return 1; }
    ./tools/hiveset "$H" set-dword 'ControlSet001\Control\CrashControl' CrashDumpEnabled 0 >/dev/null
    ./tools/hiveset "$H" set-dword 'ControlSet001\Control\CrashControl' AutoReboot 1 >/dev/null
    ./tools/hiveset "$H" set-dword "$LS" Start 0 >/dev/null
    [ -f "$dir/hive.sh" ] && . "$dir/hive.sh"
    python3 - "$H" <<'EOF' || { log "  !! dirty hive"; return 1; }
import struct,sys
d=open(sys.argv[1],'rb').read(0x1000); a,b=struct.unpack_from('<II',d,4)
sys.exit(0 if a==b else 1)
EOF

    # --- mount
    adb shell 'mkdir -p /mnt/win; umount /mnt/win 2>/dev/null; mount.ntfs /dev/block/by-name/win /mnt/win 2>/dev/null' >/dev/null
    local m
    m=$(adb shell 'grep " /mnt/win " /proc/mounts' | tr -d '\r')
    case "$m" in
        *" rw,"*) : ;;
        *)  log "  dirty volume -> fsck.ntfs -d"
            adb shell 'umount /mnt/win 2>/dev/null; fsck.ntfs -d /dev/block/by-name/win >/dev/null 2>&1; mount.ntfs /dev/block/by-name/win /mnt/win 2>/dev/null' >/dev/null
            m=$(adb shell 'grep " /mnt/win " /proc/mounts' | tr -d '\r')
            case "$m" in *" rw,"*) : ;; *) log "  !! volume not rw - abort round"; adb shell 'umount /mnt/win' >/dev/null 2>&1; return 1;; esac;;
    esac

    # --- push
    adb shell 'rm -f /mnt/win/Windows/System32/config/SYSTEM.LOG1 /mnt/win/Windows/System32/config/SYSTEM.LOG2' >/dev/null 2>&1
    adb push "$H" /mnt/win/Windows/System32/config/SYSTEM >/dev/null || { log "  !! hive push failed"; return 1; }
    adb push kmd/lab/odinlab.signed.sys /mnt/win/Windows/System32/drivers/odinlab.sys >/dev/null || { log "  !! drv push failed"; return 1; }
    adb shell 'mkdir -p /mnt/win/woa-diag' >/dev/null
    adb push "$dir/lab.txt" /mnt/win/woa-diag/lab.txt >/dev/null || { log "  !! script push failed"; return 1; }
    adb shell 'rm -f /mnt/win/woa-diag/lab.out; : > /mnt/win/woa-diag/lab.out' >/dev/null 2>&1
    local L G
    L=$(md5 -q kmd/lab/odinlab.signed.sys)
    G=$(adb shell 'md5sum /mnt/win/Windows/System32/drivers/odinlab.sys' | tr -d '\r' | awk '{print $1}')
    [ "$L" = "$G" ] || { log "  !! driver md5 mismatch ($L vs $G)"; adb shell 'umount /mnt/win'; return 1; }

    adb shell 'sync; umount /mnt/win 2>/dev/null; sync' >/dev/null
    sleep 3

    # --- boot
    UEFI="$IMG" ./tools/odinctl.sh win 2>&1 | tail -1 | sed 's/^/  /' >>"$LOG"
    if out/waitboot.sh "$to" "$name" >>"$LOG" 2>&1; then
        log "  returned after $(( $(date +%s)-t0 ))s"
    else
        log "  !! NO RETURN after ${to}s -> trying to recover"
        fastboot -s $SER boot "$TWRP" >/dev/null 2>&1
        if ! ensure_recovery; then log "  !! recovery failed"; return 1; fi
    fi

    # --- harvest
    mkdir -p "logs/auto/$name"
    adb shell 'umount /mnt/win 2>/dev/null; mount.ntfs -o ro /dev/block/by-name/win /mnt/win 2>/dev/null' >/dev/null
    adb pull /mnt/win/woa-diag/lab.out "logs/auto/$name/lab.out" >/dev/null 2>&1 \
        && log "  lab.out $(stat -f%z "logs/auto/$name/lab.out") B" \
        || log "  !! no lab.out"
    adb pull /mnt/win/woa-diag/lab.txt "logs/auto/$name/lab.txt" >/dev/null 2>&1
    adb shell 'sync; umount /mnt/win' >/dev/null 2>&1
    return 0
}

# ---------------------------------------------------------------- main loop
log "########## autorun start (queue=$QUEUE) ##########"
for dir in $(ls -d "$QUEUE"/*/ 2>/dev/null | sort); do
    [ -f "$QUEUE/STOP" ] && { log "STOP file present - stopping"; break; }
    [ -f "$dir/skip" ] && { log "=== $(basename "$dir") skipped"; continue; }
    [ -f "$dir/lab.txt" ] || { log "=== $(basename "$dir") has no lab.txt - skipped"; continue; }
    run_round "$dir"
    sleep 5
done
log "########## autorun done ##########"
