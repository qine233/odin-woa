#!/usr/bin/env bash
# set_uac_off.sh - offline: disable UAC on the phone's Windows volume.
#
# Why: Winlogon\Userinit runs C:\OdinStage.cmd in the *user* session, so with
# EnableLUA=1 every mutating call (pnputil, bcdedit, reg add HKLM) fails with
# "access denied" - exactly what round 1 logged.  Turning EnableLUA off makes
# LSA hand the logon a single *unfiltered* token instead of
# user + filtered-admin, so the OOBE account really is an administrator and no
# consent prompt is involved.
#
# The volume must be mountable read-write (i.e. not dirty).  If it is dirty this
# refuses rather than touching it - see round.sh push for the ESP detour.
set -euo pipefail
cd "$(dirname "$0")/.."

SER=${ANDROID_SERIAL:?set ANDROID_SERIAL}
W=/mnt/win
HIVE=$W/Windows/System32/config/SOFTWARE
STAMP=$(date +%Y%m%d-%H%M%S)
LOCAL=/tmp/SOFTWARE.uacoff.hive
K='Microsoft\Windows\CurrentVersion\Policies\System'

say() { printf '\n== %s\n' "$*"; }

say "[0/5] preflight"
adb -s $SER get-state
adb -s $SER shell "umount $W 2>/dev/null; umount -l $W 2>/dev/null; sleep 1; mkdir -p $W
  mount.ntfs /dev/block/by-name/win $W 2>&1 | head -3
  grep ' /mnt/win ' /proc/mounts"
adb -s $SER shell "grep ' /mnt/win ' /proc/mounts | grep -q ' rw,' || { echo '!! volume not writable (dirty?)'; exit 1; }"

say "[1/5] backup + pull SOFTWARE"
mkdir -p backup
adb -s $SER pull "$HIVE" "backup/SOFTWARE.pre-uacoff-$STAMP.hive" | tail -1
cp "backup/SOFTWARE.pre-uacoff-$STAMP.hive" "$LOCAL"

say "[2/5] edit local copy"
"$PWD/tools/hiveset" "$LOCAL" set-dword "$K" EnableLUA                   0
"$PWD/tools/hiveset" "$LOCAL" set-dword "$K" ConsentPromptBehaviorAdmin  0
"$PWD/tools/hiveset" "$LOCAL" set-dword "$K" PromptOnSecureDesktop       0
"$PWD/tools/hiveset" "$LOCAL" set-dword "$K" EnableInstallerDetection    0
"$PWD/tools/hiveset" "$LOCAL" ls "$K" | grep -iE 'EnableLUA|ConsentPrompt|PromptOnSecure|EnableInstaller'

say "[3/5] push back"
adb -s $SER push "$LOCAL" "$HIVE" | tail -1
adb -s $SER shell "sync; md5sum $HIVE"
echo "   local md5: $(md5 -q "$LOCAL")"

say "[4/5] verify by reading it back with hivex"
adb -s $SER pull "$HIVE" /tmp/SOFTWARE.uacoff.verify | tail -1
printf 'cd %s\nlsval\nquit\n' "$(echo "$K" | sed 's/\\/\\\\/g')" | hivexsh /tmp/SOFTWARE.uacoff.verify 2>&1 | grep -iE 'EnableLUA|ConsentPromptBehaviorAdmin|PromptOnSecureDesktop'

say "[5/5] unmount"
adb -s $SER shell "sync; umount $W; sleep 1; grep ' /mnt/win ' /proc/mounts || echo UNMOUNTED"
echo UAC_OFF_DONE
