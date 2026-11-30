# Xiaomi MIX 4 (`odin`) — Windows 11 ARM64 (WoA)

Windows 11 Pro 24H2 ARM64 bring-up for **Xiaomi MIX 4 (`odin`, SM8350-AC / Snapdragon 888+)**, including a from-scratch native ARM64 Windows HID multi-touch driver (`odintouch.sys`), custom UEFI initialization (`OdinTouchInitDxe`), ACPI SSDTs, and build/hive-editing scripts.

## Current Status

| Component | Status | Notes |
| --- | --- | --- |
| **Display (1080×2400)** | Working | Full-screen `SimpleFbDxe` + Windows `BasicDisplay.sys` |
| **Touchscreen (ST FTM5 / `st_fts_k8`)** | Working | Native 10-finger HID miniport [`odintouch.sys`](odintouch/odintouch.c) over `qupv3_se11_spi@0x00A8C000`, direct RPMh `ldoc2` (1.8V) + TLMM `AVDD` (GPIO 132) + GCC SE11 clocks; strict `0x13/0x23/0x33` + `FTS_TOUCH_FINGER` filtering |
| **Volume +/- & Power Buttons** | Working | Integrated into [`odintouch.sys`](odintouch/odintouch.c) via read-only SPMI PMIC arbiter observer ([`OdinSpmiKeys.h`](odintouch/OdinSpmiKeys.h)), reporting standard Windows HID Consumer Control (Volume +/-) & System Control (Power) |
| **UFS Storage** | Working | Native Windows UFS on `sda34` (`win`) + `sda33` (`esp`) |
| **xHCI USB Controller (`PNP0D10`)** | Partial | `USBXHCI.SYS` + `UsbHub3.sys` load and start cleanly (`PORTSC1/2` powered), but Type-C 5V OTG VBUS requires ADSP (`PMIC GLINK` / `qcusbcucsi8350`), which depends on `qcpep8350` |
| **Onboard Wi-Fi (QCA6490 / WCN6855)** | Blocked on `qcpep` | Hardware confirmed on `pcie@1c00000` (`PCI0`) with firmware (`amss.bin`, `bdwlan.e*`) in `modem_a`; `qcppx8350` + `pci.sys` start without `qcpep`, but ECAM `0x60000000` faults unless `PCIE_0_GDSC` is powered via `qcpep8350` |
| **4G/5G (MPSS) & Modern Standby (Sleep)** | Blocked on `qcpep` | Require `qcpep8350` + `qcpil` / `qcdx8350` |
| **`qcpep8350` / `ClockDxe`** | Blocked | `ClockDxe.efi` hangs during load even with stock `DisplayDxe` + `CPRDxe` + `Panel_K8` XML (`USE_CUSTOM_DISPLAY_DRIVER=1`), and `qcpep8350.sys` triggers the same SoC lockup in Windows — pointing to an SM8350-AC (`odin`) XBL/RPMh/ClockBSP handoff mismatch |

## Repository Layout

- [`odintouch/`](odintouch/) — Native ARM64 Windows HID touchscreen miniport driver (`odintouch.c`, `wdm_min.h`, `odintouch.inf`, `build.sh`, `.def` import stubs, `loaddrv.c` WinPE loader test)
- [`uefi/OdinTouchInitDxe/`](uefi/OdinTouchInitDxe/) — UEFI DXE driver initializing QUP1/SE11 clocks, TLMM touch GPIOs, DWC3.1 Host-mode reset, and `UsbPwrCtrlDxe` VBUS hook
- [`uefi/acpi/`](uefi/acpi/) — `SSDT_TOUCH.asl` (`ACPI\ODIN0001`), `SSDT_USB.asl` (`ACPI\PNP0D10`), and `AcpiTables.inf`
- [`build-uefi.sh`](build-uefi.sh) — Builds BootShim + `Mu-Silicium` `odinPkg` and packs `out/uefi-odin-woa-DEBUG.img`
- [`build-win11-image.sh`](build-win11-image.sh) — Builds/prepares the Windows 11 ARM64 image
- [`win11-work/`](win11-work/) — Unattend XMLs and offline QEMU WinPE registry/BCD editing scripts (`hive-edit/*.cmd`)
- [`HANDOFF.md`](HANDOFF.md) & [`OPERATIONS.md`](OPERATIONS.md) — Detailed bring-up handoff notes and operation log

## Building `odintouch.sys` (macOS / LLVM)

Prerequisites: Homebrew `llvm`, `lld`, and `osslsigncode`.

1. Generate a self-signed test root certificate (kept out of git):
   ```bash
   cd odintouch
   openssl req -x509 -newkey rsa:2048 -nodes -days 3650 \
     -config cert.cnf -keyout testkey.pem -out testcert.pem
   openssl x509 -in testcert.pem -outform DER -out testcert.der
   ```
2. Build and sign the ARM64 driver:
   ```bash
   ./build.sh
   ```
   Produces `odintouch.signed.sys` linked with WDK-compatible kernel PE flags (`/SUBSYSTEM:NATIVE,10.00 /DRIVER /BASE:0x1C0000000 /TSAWARE:NO /DYNAMICBASE /RELEASE` + `IMAGE_SCN_MEM_NOT_PAGED`).
3. Enable `testsigning on` in the Windows BCD, import `testcert.der` into `ROOT` and `TrustedPublisher`, and install `odintouch.signed.sys` to `C:\Windows\System32\drivers\odintouch.sys`.

## Booting via Fastboot (Non-Destructive RAM Boot)

```bash
fastboot boot out/uefi-odin-woa-DEBUG.img
```

> Never overwrite `boot_a` (Recovery), `xbl`, `abl`, `modem`, or `persist`.
