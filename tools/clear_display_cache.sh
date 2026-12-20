#!/usr/bin/env bash
# clear_display_cache.sh - wipe the offline Windows display/monitor configuration cache
# out of the extracted tree's SYSTEM hive.
#
# Why: Windows caches per-monitor EDID + mode sets under
#   HKLM\SYSTEM\CurrentControlSet\Control\GraphicsDrivers\{Configuration,Connectivity,ScaleFactors}
# The QEMU install baked in QEMU's virtual monitor (ramfb, 800x600).  Carrying that to the
# phone can force a bogus resolution / black panel on first boot, so the cache is cleared
# before deploy and Windows re-enumerates the real DSI panel.
#
# Usage: clear_display_cache.sh /tmp/qemu25
set -euo pipefail
cd "$(dirname "$0")/.."

TREE="${1:-/tmp/qemu25}"
HIVE="$TREE/Windows/System32/config/SYSTEM"
[ -f "$HIVE" ] || { echo "!! no SYSTEM hive at $HIVE"; exit 1; }

HS=./tools/hiveset
CS=ControlSet001\\Control\\GraphicsDrivers

echo "== current control set"
$HS "$HIVE" get 'Select' Current || true

for k in Configuration Connectivity ScaleFactors MonitorDataStore; do
  echo "== before: $k"
  $HS "$HIVE" ls "$CS\\$k" 2>&1 | head -6 || true
done

for k in Configuration Connectivity ScaleFactors; do
  echo "== delkey $CS\\$k"
  $HS "$HIVE" delkey "$CS\\$k" 2>&1 || echo "   (absent)"
done

echo "== after"
for k in Configuration Connectivity ScaleFactors MonitorDataStore; do
  printf '%-18s ' "$k"
  if $HS "$HIVE" ls "$CS\\$k" >/tmp/_dl 2>&1; then
    echo "STILL PRESENT ($(wc -l </tmp/_dl | tr -d ' ') subkeys)"
  else
    echo "CLEARED"
  fi
done
echo CLEAR_DISPLAY_CACHE_DONE
