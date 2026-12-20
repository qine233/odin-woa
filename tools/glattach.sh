#!/usr/bin/env bash
# glattach.sh - give one Windows application Mesa OpenGL 4.6 (llvmpipe, CPU).
#
# Copies the four Mesa DLLs next to the target exe. opengl32.dll is NOT in the
# KnownDLLs list, so an app-local copy wins over C:\Windows\System32\opengl32.dll
# (which only offers GDI Generic 1.1). Do NOT copy into System32 (WRP-protected).
#
#   usage: tools/glattach.sh '/mnt/win/Program Files/SomeApp'
#          tools/glattach.sh /mnt/win/Program\ Files/SomeApp --remove
#
# Notes:
#  - Processes already running keep the old DLL; restart the app.
#  - Only OpenGL/GLES is affected. D3D stays on WARP; this does not touch the GPU.
#  - Must run while the Windows partition is NOT booted (device in TWRP).
set -euo pipefail
cd "$(dirname "$0")/.."
DEST="${1:?usage: tools/glattach.sh <app-dir-on-/mnt/win> [--remove]}"
MODE="${2:-install}"
SRC="/mnt/win/mesa/llvmpipe"
DLLS=(opengl32.dll libEGL.dll libGLESv2.dll libGLESv1_CM.dll)

./tools/odinctl.sh mount >/dev/null 2>&1 || true
adb shell "test -d '$DEST'" || { echo "no such dir on device: $DEST"; exit 1; }

if [ "$MODE" = "--remove" ]; then
  for f in "${DLLS[@]}"; do adb shell "rm -f '$DEST/$f'"; done
  echo "removed Mesa DLLs from $DEST"
else
  for f in "${DLLS[@]}"; do
    adb shell "cp -f '$SRC/$f' '$DEST/$f'" && echo "  + $f"
  done
  echo "installed Mesa into $DEST"
  echo "restart the application; check GL_RENDERER with the app itself"
fi

adb shell 'sync; umount /mnt/win 2>/dev/null; sync; echo UM' | tail -1
adb shell 'fsck.ntfs -n /dev/block/by-name/win 2>&1 | tail -1' | tail -1
