@echo off
set CFG=
for %%D in (C D E F G H I J) do (
  if exist %%D:\SYSTEM if not exist %%D:\Windows set CFG=%%D:
)
echo CFG=%CFG% > %CFG%\pep6.log
reg load HKLM\OFFSYS %CFG%\SYSTEM >> %CFG%\pep6.log 2>&1
reg query HKLM\OFFSYS\ControlSet001\Enum\ACPI\QCOM1A17\0 /s >> %CFG%\pep6.log 2>&1
reg query HKLM\OFFSYS\ControlSet001\Services\qcpep /s >> %CFG%\pep6.log 2>&1

for %%K in (
  "HKLM\OFFSYS\ControlSet001\Services\qcpep\Parameters"
  "HKLM\OFFSYS\ControlSet001\Enum\ACPI\QCOM1A17\0\Device Parameters"
  "HKLM\OFFSYS\ControlSet001\Enum\ACPI\QCOM1A17\0\Device Parameters\Parameters"
) do (
  reg add %%K /v EnableProcessorManagement /t REG_DWORD /d 0 /f >> %CFG%\pep6.log 2>&1
  reg add %%K /v DisableCpuVdd /t REG_DWORD /d 1 /f >> %CFG%\pep6.log 2>&1
  reg add %%K /v DisableSystemLPM /t REG_DWORD /d 1 /f >> %CFG%\pep6.log 2>&1
  reg add %%K /v DisableIdleCallbacks /t REG_DWORD /d 1 /f >> %CFG%\pep6.log 2>&1
  reg add %%K /v DisableL2Collapse /t REG_DWORD /d 1 /f >> %CFG%\pep6.log 2>&1
  reg add %%K /v DisableL2GDHS /t REG_DWORD /d 1 /f >> %CFG%\pep6.log 2>&1
  reg add %%K /v DisableL2Ret /t REG_DWORD /d 1 /f >> %CFG%\pep6.log 2>&1
  reg add %%K /v DisableCCI /t REG_DWORD /d 1 /f >> %CFG%\pep6.log 2>&1
  reg add %%K /v DisableBWMonBusDCVS /t REG_DWORD /d 1 /f >> %CFG%\pep6.log 2>&1
  reg add %%K /v DisablePCE /t REG_DWORD /d 1 /f >> %CFG%\pep6.log 2>&1
  reg add %%K /v DisableAVS /t REG_DWORD /d 1 /f >> %CFG%\pep6.log 2>&1
  reg add %%K /v CprFlags /t REG_DWORD /d 0 /f >> %CFG%\pep6.log 2>&1
)

reg unload HKLM\OFFSYS >> %CFG%\pep6.log 2>&1
echo DONE >> %CFG%\pep6.log
wpeutil shutdown
