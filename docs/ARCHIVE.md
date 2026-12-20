# Archive — 2026-12-21

This repository snapshot freezes the bring-up work up to the **round H48 (odinpep v18) preparation**. It contains source code, scripts, patches, configuration, handoff notes and evidence summaries only.

## What is included

| Path | Contents |
| --- | --- |
| `odintouch/`, `uefi/`, top-level build scripts | Touch/keys miniport, UEFI DXE/ACPI sources, image build scripts |
| `kmd/` | Adreno 660 WDDM KMD (`kmd/q2qa660`), experimental PEP plugin (`kmd/odinpep/odinpep.c` = v18, with `.bak_*` history), WDDM sample work (`kmd/kmdod`, `kmd/wds-odin`), RPMH/dxpatch/probe drivers, GL/Vulkan probes |
| `mesa-build/` | Mesa Topaz/freedreno changes as `patches/mesa-modified-20261221.diff` (61 files, +6466/-485 vs `62f1e49`) plus 17 new files under `patches/new-files/`, cross-compile configs (`*.ini`), and LLVM/lld wrapper scripts; see `mesa-build/README.md` |
| `d3dtest/`, `diagtools/`, `vkprobe/`, `umd_stub/` | Graphics, Vulkan and UMD probe/test sources |
| `tools/` | Host analysis/tooling: PE/DSDT parsers, registry-hive helpers (`hiveset*.py`, `regf_locate.py`), `ntfs_raw.py`, deploy helpers, `gen_kmd_firmware.py`. Serial numbers replaced with `ODIN_SERIAL_PLACEHOLDER` / `ANDROID_SERIAL` / `SER` placeholders |
| `analysis/` | Python PE inspection helper scripts only (generated `.dis`/`.err` are ignored) |
| `archive/rounds/roundH44..roundH48` | H44–H48 deployment, raw-cluster patch and pull scripts; see `archive/rounds/README.md` |
| `docs/` | `odin-bringup-log.md` (§1–§291), `odin-progress.md`, `odin-pending-features.md`, audio/self-driver/GPU plans, `odin-image-load-night.md`, `odin-mesa-gl-demo.png`, `evidence/peplog_h47_resident.txt` |

## Current device state at archive time

- Device was in **TWRP recovery** (adb available), `/mnt/win` mounted read-only; no background jobs running.
- **H46/H47** deployed and pulled; H47 kernel log was recovered from NTFS **MFT record 2659** (resident `$DATA`, 3621 B). The recovered text (`docs/evidence/peplog_h47_resident.txt`) starts with `=== LIVE OPEN p=0 tries=30 ok=1 ===`, then DriverEntry, live thread creation, EPSS domain/target setup (`dom0/1/2`, target `15/15/20` readback `0x0F/0x0F/0x14`), EPSS LUT dumps and `PEP_OPPS` output. It truncates at the sixth `EPSS_LUT` line (`dom2 i=0x14`), before `PEP_OPP_DONE` / `PEPREG` / `EVT` / `HB`: the live logging thread worked, but boot still reset before user-mode. New files were resident MFT records with metadata only in `$LogFile` (not checkpointed), which is why ntfs-3g read-only mounts did not list them.
- **H48 (odinpep v18)** is **built but not deployed**: source is `kmd/odinpep/odinpep.c` (v18; v17e backup `odinpep.c.bak_v17e`), signed driver md5 `629f7b666c01d325f3263f87da007958` (40912 B) lives only in local `out/umdtest/roundH48/`. v18 switches live logging to existing non-resident scratch files (`C:\woa-diag\topaz_prev\umd-1708/1712/1696.log`) with `<ODIN-EOF>` sentinels and HB/HB2 every ~480 ms. Only `raw_fix_system_h48.py` and `raw_patch_h48.py` are archived; there is no H48 `.cmd`/deploy/pull script yet.
- **Not claimed as verified:** CPU high-frequency scaling, hardware video decode, Vulkan stability, D3D12, or Genshin Impact full launch (`0xC0000374` heap corruption remains open).

## Evidence and reports

- `docs/odin-bringup-log.md` — full chronological log (§289 H46, §290 H47, §291 MFT recovery + v18/H48 + archive).
- `docs/odin-progress.md`, `docs/odin-pending-features.md` — top entries updated 2026-12-21.
- `docs/evidence/peplog_h47_resident.txt` — extracted H47 live log (3621 B). Raw `mft_h47.bin` (1.17 GB) and `$LogFile` dump (64 MB) are local-only.

## Intentionally kept out of git (local only)

These either contain third-party/vendor material, secrets, binaries, or are too large for a source archive:

- `out/`, `backup/` — builds, signed drivers/DLLs, firmware payloads, round outputs and device backups (GiB-scale).
- `drivers/` — vendor QC8350/Windows driver packages.
- `logs/` (~5 GB) — raw device pulls, dumps, traces.
- `win25-work/` (~38 GB) — QEMU Windows images/EFI vars/screenshots.
- `cfgstage/` (~148 MB), `winreg/` (~37 MB) — registry hive staging and backups.
- `fw/` — Qualcomm firmware blobs (`a660_gmu.bin`, `a660_sqe.fw`, `a660_zap.elf`).
- `kmd/q2qa660/fw_*.inc` — generated firmware C arrays (not redistributable Qualcomm firmware); regenerate with `python3 tools/gen_kmd_firmware.py --gmu ... --sqe ... --qcdxkm ... --out kmd/q2qa660`.
- `certs/`, `pki/` — test signing certificates and private keys.
- `payload/` and `tools/OdinGpuProbe.cmd`, `tools/OdinLab2.cmd`, `tools/OdinAutoReport.cmd` — legacy queue/automation `.cmd` files containing `shutdown`/`watchdog`; excluded to keep the repo free of automatic power-off commands (existing tracked `win11-work/*.cmd` are historical and were left untouched).
- `kmd/wds/` — nested upstream `Windows-driver-samples` git clone; its odin modifications are archived as `kmd/wds-odin/KMDOD-modified.diff` + new `.cxx` files.
- `analysis/*.dis`, `analysis/*.dis.err` (~150 MB disassembly), `mesa-build/venv/`, `mesa-build/build-*/`, `mesa-build/zlib-obj/`, `mesa-build/*.log`, `*.bak*` build config backups, `tools/clrvals`, `tools/hiveset` binaries, `*.obj.tmp`.
- Full Mesa source tree (`/private/tmp/mesa` on the build host) — only the diff and new files are archived in `mesa-build/patches/`.

## Safety constraints preserved

- Do not overwrite UEFI/GPT partitions; only `fastboot set_active a` + `fastboot boot out/umdtest/roundAUD99/uefi-odin-woa-AUD88.img` were used in recent rounds.
- Dirty NTFS volumes: mount read-only, patch raw clusters in place; never run `fsck.ntfs`/`ntfsfix`. ESP FAT32 may be checked with `/system/bin/fsck.fat -a`.
- No automatic shutdown/reboot in newly added `.cmd` files.
- Device serial numbers were replaced with placeholders in all newly archived scripts/docs.
