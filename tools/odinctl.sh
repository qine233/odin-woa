#!/usr/bin/env bash
# ============================================================================
# odinctl.sh - unattended control loop for the Xiaomi MIX 4 (odin) WoA bringup
#
# Everything that can be automated from the host lives here: state detection,
# booting TWRP, mounting the Windows volume, installing the driver, flipping the
# opt-in registry switches, booting UEFI, and pulling the black-box log.
#
# Usage:
#   odinctl.sh state                 # where is the phone right now
#   odinctl.sh twrp                  # boot TWRP and wait for adb
#   odinctl.sh mount                 # fsck + mount Windows volume
#   odinctl.sh log                   # print C:\Windows\odinkmdod.log
#   odinctl.sh getlog [dest]         # pull the log to the host
#   odinctl.sh push [--bl N] [--deadman S]
#   odinctl.sh win                   # unmount, boot UEFI (Windows)
#   odinctl.sh rollback              # restore odinKmdod.sys.stage1
#   odinctl.sh where                 # after a reset: did we land in TWRP/fastboot?
# ============================================================================
set -uo pipefail

SER=${ANDROID_SERIAL:?set ANDROID_SERIAL}
ROOT=$HOME/.gemini/antigravity/scratch/woa-odin
SYS="$ROOT/kmd/kmdod/out/odinKmdod.sys"
TWRP=$HOME/Downloads/twrp-3.7.0_11-0-odinx.img
UEFI="${UEFI:-$ROOT/out/uefi-odin-woa-WIFI-VENUS57.img}"   # env override honoured (was hard-coded)
HIVE=/opt/homebrew/bin/hivexsh
WIN=/mnt/win
DLOG="$WIN/Windows/odinkmdod.log"
DSYS="$WIN/Windows/System32/drivers/odinKmdod.sys"

say() { printf '\033[1m== %s\033[0m\n' "$*"; }
warn() { printf '\033[33m!! %s\033[0m\n' "$*"; }

state() {
    if fastboot devices 2>/dev/null | grep -q "$SER"; then echo fastboot; return; fi
    local d
    d=$(adb devices 2>/dev/null | awk -v s="$SER" '$1==s {print $2}')
    case "$d" in
        recovery|device|sideload) echo "$d" ;;
        *) echo none ;;
    esac
}

wait_state() { # wait_state <target> <timeout_sec>
    local target=$1 timeout=${2:-120} i=0 s
    while [ $i -lt "$timeout" ]; do
        s=$(state)
        if [ "$s" = "$target" ]; then echo "$s"; return 0; fi
        sleep 1; i=$((i+1))
    done
    echo "$(state)"; return 1
}

# The bootloader counts unsuccessful boots and marks slot a unbootable after
# enough failures, after which it refuses even `fastboot boot` with
# "Failed to load/authenticate boot image: Load Error". Resetting the slot
# clears the counter and makes the downloaded image bootable again.
fix_slot() {
    fastboot -s $SER set_active a >/dev/null 2>&1 || true
}

fb_boot() { # fb_boot <img>
    local img=$1 out
    fix_slot
    out=$(fastboot -s $SER boot "$img" 2>&1)
    if echo "$out" | grep -q "Failed to load/authenticate"; then
        warn "bootloader rejected the image; resetting slot a and retrying"
        fix_slot
        sleep 3
        out=$(fastboot -s $SER boot "$img" 2>&1)
    fi
    echo "$out" | tail -2
}

cmd_twrp() {
    local s; s=$(state)
    if [ "$s" = "recovery" ]; then say "already in TWRP"; return 0; fi
    if [ "$s" != "fastboot" ]; then warn "neither fastboot nor recovery (state=$s)"; return 1; fi
    say "booting TWRP"
    fb_boot "$TWRP"
    wait_state recovery 180 >/dev/null || { warn "TWRP did not come up"; return 1; }
    say "TWRP up"
}

cmd_mount() {
    say "fsck + mount Windows volume"
    adb shell 'umount /mnt/win 2>/dev/null; fsck.ntfs /dev/block/by-name/win 2>&1 | tail -3; mkdir -p /mnt/win; mount.ntfs /dev/block/by-name/win /mnt/win && echo MOUNTED'
}

is_mounted() {
    adb shell "mount" 2>/dev/null | grep -q " on $WIN " 
}

ensure_mount() { # idempotent: verify via mount table, force mount on mismatch
    if is_mounted && adb shell "test -d $WIN/Windows" >/dev/null 2>&1; then
        return 0
    fi
    cmd_mount
    is_mounted && adb shell "test -d $WIN/Windows" >/dev/null 2>&1
}

# read a DWORD back out of the offline hive (0 if absent) -> proves the write worked
get_param() { # get_param <name> [keypath]
    local name=$1 key=${2:-'ControlSet001\Services\QCDX\Parameters'}
    ensure_mount >/dev/null 2>&1 || return 1
    adb exec-out cat "$WIN/Windows/System32/config/SYSTEM" > /tmp/SYSTEM.chk 2>/dev/null
    /opt/homebrew/bin/hivexget /tmp/SYSTEM.chk "$key" "$name" 2>/dev/null \
        | tr -d '\r' | awk '{print $NF}' | head -1
}

cmd_log() {
    adb shell "cat $DLOG 2>/dev/null" | tr -d '\r'
}

cmd_getlog() {
    local dest=${1:-$HOME/.gemini/antigravity/scratch/woa-odin/logs/last.log}
    mkdir -p "$(dirname "$dest")"
    adb shell "cat $DLOG 2>/dev/null" | tr -d '\r' > "$dest"
    say "saved $dest ($(wc -l < "$dest" | tr -d ' ') lines)"
}

# Set one or more DWORDs under Services\QCDX\Parameters in the offline hive.
# NOTE: hivexsh 'setval N' REPLACES every value at the node, so we must re-emit the
# existing values (read via 'lsval') plus ours. That was the bug all along.
set_dwords() { # set_dwords <keypath> Name Val [Name Val ...]
    local key=$1; shift
    ensure_mount || return 1
    adb exec-out cat "$WIN/Windows/System32/config/SYSTEM" > /tmp/SYSTEM.pull
    if [ "$(stat -f%z /tmp/SYSTEM.pull)" -lt 1000000 ]; then warn "hive pull too small"; return 1; fi
    cp /tmp/SYSTEM.pull /tmp/SYSTEM.edit
    printf 'cd \\%s\nlsval\nquit\n' "$key" > /tmp/hive.ls
    $HIVE /tmp/SYSTEM.edit < /tmp/hive.ls 2>/dev/null | tr -d '\r' > /tmp/hive.vals

    local pairs=""
    while [ $# -ge 2 ]; do pairs="$pairs $1=$2"; say "registry: $key\\$1 = $2"; shift 2; done
    local oldpwd="$key"
    awk -v new="$pairs" '
        BEGIN { n=split(new,a," "); for(i=1;i<=n;i++){ split(a[i],kv,"="); nn[kv[1]]=kv[2]+0 } }
        /^"[^"]+"=/ {
            line=$0
            name=line; sub(/^"/,"",name); sub(/".*/,"",name)
            if (name in nn) next
            val=line; sub(/^[^=]*=/,"",val)
            if (val !~ /^dword:/) next
            sub(/^dword:/, "dword:0x", val)   # base-0 parse: 0x prefix is mandatory for hex
            k++; kn[k]=name; kv2[k]=val
        }
        END {
            m=0; for (x in nn) m++
            print "setval " (k+m)
            for (i=1;i<=k;i++) { print kn[i]; print kv2[i] }
            for (x in nn) { printf("%s\ndword:0x%08x\n", x, nn[x]) }
            print "commit"
            print "quit"
        }' /tmp/hive.vals > /tmp/hive.cmd

    echo "cd \\$oldpwd" | cat - /tmp/hive.cmd > /tmp/hive.in
    if ! $HIVE -w /tmp/SYSTEM.edit < /tmp/hive.in > /tmp/hive.out 2>&1; then
        cat /tmp/hive.out; return 1
    fi
    adb push /tmp/SYSTEM.edit "$WIN/Windows/System32/config/SYSTEM" >/dev/null || return 1
    adb shell "rm -f $WIN/Windows/System32/config/SYSTEM.LOG1 $WIN/Windows/System32/config/SYSTEM.LOG2 2>/dev/null; true"
    say "registry written"
}

# thin wrappers: the driver's opt-in switches live under QCDX\Parameters
set_param() { set_dwords 'ControlSet001\Services\QCDX\Parameters' "$@"; }

# no crash dump + auto reboot => a bugcheck lands back in TWRP in seconds
cmd_nodump() { set_dwords 'ControlSet001\Control\CrashControl' CrashDumpEnabled 0 AutoReboot 1; }

cmd_push() {
    local bl="" deadman=""
    while [ $# -gt 0 ]; do
        case "$1" in
            --bl) bl=$2; shift 2 ;;
            --deadman) deadman=$2; shift 2 ;;
            *) shift ;;
        esac
    done
    [ -f "$SYS" ] || { warn "no build at $SYS"; return 1; }
    ensure_mount || { warn "Windows volume not mounted"; return 1; }
    say "installing $(md5 -q "$SYS") ($(stat -f%z "$SYS") B)"
    adb shell "test -f $DSYS.stage1 || cp -f $DSYS $DSYS.stage1"
    adb push "$SYS" "$DSYS" | tail -1
    adb shell "rm -f $DLOG; md5sum $DSYS"
    local args=""
    [ -n "$bl" ] && args="$args BlTest $bl"
    [ -n "$deadman" ] && args="$args BlDeadmanSec $deadman"
    [ -n "$args" ] && set_param $args
    adb shell "sync; umount $WIN 2>/dev/null; echo SYNCED"
}

cmd_win() {
    local s; s=$(state)
    if [ "$s" = "recovery" ]; then
        adb reboot bootloader >/dev/null 2>&1
        wait_state fastboot 60 >/dev/null || { warn "no fastboot after reboot"; return 1; }
    elif [ "$s" != "fastboot" ]; then
        warn "cannot boot Windows from state=$s"; return 1
    fi
    say "booting UEFI (Windows)"
    fb_boot "$UEFI"
}

cmd_rollback() {
    say "rolling back to odinKmdod.sys.stage1"
    adb shell "cp -f $DSYS.stage1 $DSYS && rm -f $DLOG && ls -l $DSYS && sync && umount $WIN 2>/dev/null; echo ROLLED_BACK"
}

# After a reset, find out where the phone landed (this decides whether the loop
# can be fully unattended).
# Fully unattended cycle: recover -> mount -> install -> set switches -> boot ->
# wait for the device to come back on its own -> pull the log.
# Any hang is broken by the deadman bugcheck; boot_a now holds TWRP, so the reset
# lands back in TWRP (validated: fastboot reboot -> TWRP adb in ~30 s).
cmd_cycle() {
    local bl="" deadman="" timeout=600 t0
    while [ $# -gt 0 ]; do
        case "$1" in
            --bl) bl=$2; shift 2 ;;
            --deadman) deadman=$2; shift 2 ;;
            --timeout) timeout=$2; shift 2 ;;
            *) shift ;;
        esac
    done
    cmd_twrp || return 1
    ensure_mount || { warn "cannot mount Windows"; return 1; }
    [ -f "$SYS" ] && cmd_push --bl "${bl:-}" --deadman "${deadman:-}"
    if [ -n "$bl" ]; then
        local got; got=$(get_param BlTest)
        say "verify BlTest = $got"
        [ "$got" = "$bl" ] || { warn "registry write did not stick"; return 1; }
    fi
    if [ -n "$deadman" ]; then
        say "verify BlDeadmanSec = $(get_param BlDeadmanSec)"
    fi
    cmd_win || return 1
    # fastboot still enumerates for a few seconds while the image is handed over;
    # wait for it to vanish first, otherwise the loop "returns" instantly.
    t0=$(date +%s)
    while fastboot devices | grep -q "$SER"; do sleep 2; [ $(( $(date +%s) - t0 )) -gt 60 ] && break; done
    t1=$(date +%s)
    say "waiting up to ${timeout}s for the device to come back"
    while [ $(( $(date +%s) - t1 )) -lt "$timeout" ]; do
        case "$(state)" in
            recovery) say "back in TWRP after $(( $(date +%s) - t1 ))s"; break ;;
            fastboot) say "back in FASTBOOT after $(( $(date +%s) - t1 ))s"; break ;;
        esac
        sleep 5
    done
    if [ "$(state)" = "recovery" ]; then
        ensure_mount >/dev/null 2>&1 && cmd_getlog
        cmd_log | tail -40
    else
        warn "device did not return in ${timeout}s — needs a manual power cycle"
    fi
}

cmd_where() {
    local i
    for i in $(seq 1 90); do
        case "$(state)" in
            fastboot) echo "landed in FASTBOOT after ${i}s"; return 0 ;;
            recovery) echo "landed in TWRP after ${i}s"; return 0 ;;
        esac
        sleep 1
    done
    echo "no fastboot/adb after 90s (probably booting Windows or hung)"
}

case "${1:-state}" in
    state)   state ;;
    twrp)    cmd_twrp ;;
    mount)   cmd_mount ;;
    log)     cmd_log ;;
    getlog)  shift; cmd_getlog "${1:-}" ;;
    push)    shift; cmd_push "$@" ;;
    win)     cmd_win ;;
    rollback) cmd_rollback ;;
    where)   cmd_where ;;
    param)   shift; get_param "$@" ;;
    setp)    shift; set_param "$@" ;;
    nodump)  cmd_nodump ;;
    test1|cycle) shift; cmd_cycle "$@" ;;
    *) echo "unknown command: $1"; exit 2 ;;
esac
