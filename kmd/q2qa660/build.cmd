@echo off
rem Builds Q2qA660Pnp.sys (ARM64 WDDM miniport for the Adreno 660 and the Fold3 displays).
rem Run from a Visual Studio "x64_arm64" developer prompt (cl.exe / link.exe for ARM64 in PATH).
rem WDK 10.0.26100: set WDK_INC and WDK_LIB if the kit is not in the default location.
rem The firmware include files (fw_*.inc) must be generated first: see ..\..\tools\gen_kmd_firmware.py.
setlocal
cd /d "%~dp0"
if "%WDK_INC%"=="" set "WDK_INC=C:\Program Files (x86)\Windows Kits\10\Include\10.0.26100.0"
if "%WDK_LIB%"=="" set "WDK_LIB=C:\Program Files (x86)\Windows Kits\10\Lib\10.0.26100.0\km\ARM64"
for %%f in (fw_gmu_firmware.inc fw_gmu_code.inc fw_sqe.inc fw_g1md_f0.inc) do if not exist %%f (
  echo Missing %%f: run tools\gen_kmd_firmware.py first.
  exit /b 1
)
if not exist out mkdir out
set CFLAGS=/nologo /TC /kernel /c /W4 /WX /O2 /GS /guard:cf /Zl /D_ARM64_ /D_WIN64 /I. /I"%WDK_INC%\km" /I"%WDK_INC%\km\crt" /I"%WDK_INC%\shared"
set UNITS=q2q_a660_gpu_cp_wddm136port_h4r6cv2 q2q_gmu_nc_memory q2q_a660_hfi_memory q2q_a660_tcm_load q2q_a660_gmu_fw q2q_a660_gmu_start_guard q2q_a660_hfi q2q_a660_hfi_v2 q2q_gpu_bo_live_range
set OBJS=
for %%u in (%UNITS%) do (
  cl %CFLAGS% /Foout\%%u.obj %%u.c || exit /b 1
  call set "OBJS=%%OBJS%% out\%%u.obj"
)
link /NOLOGO /DRIVER /SUBSYSTEM:NATIVE /MACHINE:ARM64 /ENTRY:GsDriverEntry /NODEFAULTLIB /DYNAMICBASE /NXCOMPAT /INTEGRITYCHECK /GUARD:CF /LIBPATH:"%WDK_LIB%" /OUT:out\Q2qA660Pnp.sys %OBJS% ntoskrnl.lib hal.lib displib.lib bufferoverflowfastfailk.lib libcntpr.lib cng.lib || exit /b 1
echo Built out\Q2qA660Pnp.sys (unsigned: sign it with your test certificate).
