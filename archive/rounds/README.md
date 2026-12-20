# Archived deployment rounds (H44–H48)

Text-only snapshots of the deployment, raw-cluster patch and pull scripts for the last five `odinpep` / PEP experiments. They are kept for reproducibility and audit; **binary drivers, built programs, and pulled logs remain in local `out/umdtest/` and `logs/`**.

| Round | Archived files | Summary |
| --- | --- | --- |
| `roundH44` | `000-h44.cmd`, `deploy_h44.sh`, `pull_h44.sh` | odinpep v17b early boot reset (~62 s); no driver logs, no user-mode output. Identified HIGH_LEVEL PEP callback logging/EPSS access as likely fault. |
| `roundH45` | `000-h45.cmd`, `000-h45.pre-raw.cmd`, `deploy_h45.sh`, `deploy_h45_raw.sh`, `pull_h45.sh`, `raw_patch_h45.py` | odinpep v17c re-signed to exact 40912 B and raw-swapped into existing `odinpep66.sys` clusters on dirty NTFS. Still reset (~75 s), but `Q2qA660Pnp\Parameters\EarlyAttempts` 0→1 proved execution reached KMD `DriverEntry`. |
| `roundH46` | `000-h46.cmd`, `deploy_h46_raw.sh`, `pull_h46.sh`, `raw_fix_system_h46.py`, `raw_patch_h46.py` | odinpep v17d. Added clean-hive raw fix (`Seq2:=Seq1`, checksum) to bypass stale LOG1/LOG2 replay. Reset (~58 s); no `peplog_h46.txt` because `CreateDisposition=4` fails on a new file, but `EarlyAttempts` 0→1 again confirmed DriverEntry reached. |
| `roundH47` | `000-h47.cmd`, `deploy_h47_raw.sh`, `pull_h47.sh`, `raw_fix_system_h47.py`, `raw_patch_h47.py` | odinpep v17e (`CreateDisposition=5`, backup paths, AddDevice retry). Reset (~57 s); ntfs-3g pull could not list new files, but MFT record 2659 yielded the resident live log (`docs/evidence/peplog_h47_resident.txt`) showing EPSS/OPPS setup running until truncation at `dom2` `EPSS_LUT`. |
| `roundH48` | `raw_fix_system_h48.py`, `raw_patch_h48.py` | Prepared for odinpep v18 (logs to existing non-resident `C:\woa-diag\topaz_prev\umd-1708/1712/1696.log` with `<ODIN-EOF>` sentinel + HB/HB2). **Not deployed**; no `.cmd`/deploy/pull scripts generated yet. |

## Notes on using the scripts

- Device serials were replaced with `ODIN_SERIAL_PLACEHOLDER` in deploy/pull/raw Python scripts, and `tools/` scripts use either `ODIN_SERIAL_PLACEHOLDER` or `${ANDROID_SERIAL:?set ANDROID_SERIAL}`. Set/export the real serial before use, or substitute it locally. Host absolute paths were replaced with `${HOME}` in shell scripts.
- `raw_fix_system_h4x.py` / `raw_patch_h4x.py` import `ntfs_raw.py` and `regf_locate.py` from `/private/tmp` in the original workflow; repository copies are in `tools/` (add `tools/` to `sys.path` or copy them next to the script).
- The raw NTFS path only works on the mapped Android `/dev/block/by-name/...` nodes in recovery with `/mnt/win` mounted read-only; never use `fsck.ntfs`/`ntfsfix`.
- All `.cmd` files here are plain ASCII CRLF batch files with no `shutdown`/`watchdog` commands; the corresponding H44–H48 Windows queue commands only collect diagnostics and exit while Windows stays running.
- Scripts contain md5 assertions against local artifacts under `out/umdtest/roundH4x/`; those artifacts are not committed, so adjust or regenerate if re-running from a clean clone.
