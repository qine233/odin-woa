# Q2qA660Pnp — Adreno 660 / display kernel driver

WDDM miniport for the Adreno 660 and the three displays of the Fold3 (inner panel, cover panel,
USB-C DisplayPort). Started from the Adreno 610 driver of
[topaz-woa](https://github.com/MakrSas/topaz-woa) and rewritten for the A660.

These are the sources of the build currently in use (`h4r6cv2bo` = `h4r6cv2` with single buffers of up to 768 MiB
instead of 256 MiB), as one flat folder: the nine
compilation units and every file they include. `q2q_a660_gpu_cp_wddm136port_h4r6cv2.c` is the main unit.
Most of the driver lives in the `.inc` files it includes:

| Files | Area |
| --- | --- |
| `q2q_gmu_*`, `q2q_hfi_*`, `q2q_a660_gmu_*`, `q2q_a660_hfi*` | GMU power-up, HFI tables and votes, ZAP |
| `q2q_gpu_cp_*`, `q2q_gpu_sqe_stage.inc` | Command processor bring-up |
| `q2q_wddm_alloc_*`, `q2q_wddm_engine_async.inc`, `q2q_wddm_render_core.inc`, `q2q_wddm_msm_umd.inc` | WDDM allocations, scheduling, the msm-like interface used by Mesa |
| `q2q_wddm_disp_*`, `q2q_wddm_scan_*`, `q2q_wddm_dsi_*`, `q2q_wddm_brightness3_covbr_own.inc` | Inner and cover panels: VidPN, MDP scan-out, DSI, brightness |
| `q2q_wddm_dp_*` | USB-C DisplayPort: AUX, PHY, link training, MDP path for the external screen |
| `q2q_wddm_dcvs11_covbr_ab_cv.inc`, `q2q_wddm_cpuperf3.inc` | GPU frequency governor |
| `q2q_wddm_fold4.inc` | Fold sensor (polled every ~128 ms), panel switching, fold state published for q2qfold |

## Build

1. Generate the firmware includes from your own files (the Qualcomm firmware is not redistributed):

   ```cmd
   python ..\..\..\tools\gen_kmd_firmware.py --gmu a660_gmu.bin --sqe a660_sqe.fw --qcdxkm qcdxkmbase8350.bin --out .
   ```

   `a660_gmu.bin` and `a660_sqe.fw` come from the phone (`/vendor/firmware`),
   `qcdxkmbase8350.bin` from the BSP (`Drivers/Graphics/DXKM`). The script checks their hashes.

2. From a Visual Studio x64→ARM64 developer prompt with WDK 10.0.26100:

   ```cmd
   build.cmd
   ```

   Output: `out\Q2qA660Pnp.sys`, unsigned. Sign it with your test certificate; the package INF is
   `q2qa660gpu.inf`.

A build from this folder matches the driver in use except for the PE and debug timestamps and the checksum.
