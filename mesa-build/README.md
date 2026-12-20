# Mesa Topaz / freedreno build archive

This directory records the modifications used to build the Adreno 660 user-mode drivers for `odin` (Windows 11 ARM64 + x64/ARM64EC):

- `q2qa660umd.dll` (D3D10/D3D11 UMD, ARM64X)
- `opengl32.dll` + `libgallium_wgl.dll` + `libglapi.dll` (freedreno WGL, ARM64X)

## Base and modifications

The full Mesa source tree is **not** committed here. Modifications were captured on 2026-12-21 from a Mesa **24.3.0-devel** checkout whose base commit was:

```
62f1e49 (grafted, viogpu_win)
```

Two parts must be applied on top of that tree:

1. **Modified tracked files** — [`patches/mesa-modified-20261221.diff`](patches/mesa-modified-20261221.diff) (426,066 bytes; 61 files changed, +6466/-485).
   Covers `src/gallium/frontends/d3d10umd/` (Topaz D3D10/D3D11 UMD, SM5 shaders, swapchain, UBO/UAV/compute paths), `src/gallium/targets/wgl/`, `src/gallium/drivers/freedreno/`, `src/freedreno/`, and related build files.
2. **New untracked files** — [`patches/new-files/`](patches/new-files/), 17 files:
   - `src/gallium/frontends/d3d10umd/TopazLimits.h`
   - `src/gallium/frontends/d3d10umd/topaz_wddm.cpp`
   - `src/gallium/targets/wgl/freedreno_wgl.c`
   - `src/freedreno/drm/wddm/**` (including `fd_wddm.c`, `fd_wddm_compat.h`, `topazgpu_escape.h`, and the `include/` shim headers)

Apply in a fresh Mesa checkout at/near `62f1e49`:

```bash
git apply --check /path/to/woa-odin/mesa-build/patches/mesa-modified-20261221.diff
git apply         /path/to/woa-odin/mesa-build/patches/mesa-modified-20261221.diff
cp -R /path/to/woa-odin/mesa-build/patches/new-files/. .
```

## Cross-compile configuration

- [`cross-arm64-mac.ini`](cross-arm64-mac.ini) — native ARM64 (AArch64 Windows) cross file (with `cross-arm64ec-mac.ini` for the ARM64EC side of ARM64X builds).
- [`clang-cl-wrap.sh`](clang-cl-wrap.sh), `bin/{clang-cl,lld-link,llvm-lib,llvm-rc}` — generic POSIX→MSVC `clang-cl`/`lld-link` wrapper set.
- `bin19/{clang-cl,lld-link,llvm-lib,llvm-rc}` — wrapper set using Homebrew `llvm@19` / `lld@19` (used for the D3D build with the newer LLVM).
- `bin/` and `bin19/` wrappers assume:
  - Homebrew LLVM/lld paths (`/opt/homebrew/opt/llvm`, `/opt/homebrew/opt/llvm@19`, `/opt/homebrew/bin/lld-link`)
  - unpacked ARM64 Windows SDK and WDK under `/tmp/winsdk-arm64` and `/tmp/wdk-arm64`
  - Mesa zlib subproject at `/tmp/mesa/subprojects/zlib-1.3.1`
  - `zlib.lib` in `mesa-build/zlib-obj/` (rebuild it for your tree; the scripts locate it relative to `mesa-build/`, or honour `MESA_ZLIB_LIBDIR`)
- Replace the `<REPO>` placeholder in the `*.ini` cross files with the absolute path of your `woa-odin` checkout (meson does not expand environment variables in cross files).
- `meson` build directories (`build-d3d10`, `build-d3d10-19`, `build-d3d10-ec`, `build-gl`, `build-gl-ec`, `build-vk`), the virtualenv, logs and `zlib-obj/` are local-only and ignored.

The resulting DLLs were signed with the local `pki/` test chain (not committed) and deployed to `C:\Windows\System32\` on the test device; see `docs/odin-bringup-log.md` for the verified D3D10/D3D11/OpenGL results and the remaining D3D11 gaps.
