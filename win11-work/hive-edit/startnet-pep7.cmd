@echo off
set CFG=
for %%D in (C D E F G H I J) do (
  if exist %%D:\SYSTEM if not exist %%D:\Windows set CFG=%%D:
)
echo CFG=%CFG% > %CFG%\pep7.log
reg load HKLM\OFFSYS %CFG%\SYSTEM >> %CFG%\pep7.log 2>&1
for %%S in (qcpep qcipcc qcppx qcsyscache qcpmic qcpmgpio QcTrEE) do (
  reg query HKLM\OFFSYS\ControlSet001\Services\%%S /v Start >nul 2>&1
  if not errorlevel 1 (
    reg add HKLM\OFFSYS\ControlSet001\Services\%%S /v Start /t REG_DWORD /d 0 /f >> %CFG%\pep7.log 2>&1
    reg delete HKLM\OFFSYS\ControlSet001\Services\%%S\StartOverride /f >> %CFG%\pep7.log 2>&1
    echo ENABLED %%S >> %CFG%\pep7.log
  )
)
reg add HKLM\OFFSYS\ControlSet001\Enum\ACPI\QCOM1A96\0 /v Service /t REG_SZ /d qcppx /f >> %CFG%\pep7.log 2>&1
reg delete HKLM\OFFSYS\ControlSet001\Enum\ACPI\QCOM1A96\0 /v Driver /f >> %CFG%\pep7.log 2>&1
reg unload HKLM\OFFSYS >> %CFG%\pep7.log 2>&1
echo DONE >> %CFG%\pep7.log
wpeutil shutdown
