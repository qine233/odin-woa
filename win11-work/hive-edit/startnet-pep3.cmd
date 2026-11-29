@echo off
set CFG=
for %%D in (C D E F G H I J) do (
  if exist %%D:\SYSTEM if not exist %%D:\Windows set CFG=%%D:
)
echo CFG=%CFG% > %CFG%\pep3.log
reg load HKLM\OFFSYS %CFG%\SYSTEM >> %CFG%\pep3.log 2>&1
reg query HKLM\OFFSYS\ControlSet001\Services\qcipcc >> %CFG%\pep3.log 2>&1
reg query HKLM\OFFSYS\ControlSet001\Enum\ACPI\QCOM1AC2\0 /v Service >> %CFG%\pep3.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Services\qcipcc /v Start /t REG_DWORD /d 0 /f >> %CFG%\pep3.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Enum\ACPI\QCOM1AC2\0 /v Service /t REG_SZ /d qcipcc /f >> %CFG%\pep3.log 2>&1
reg delete HKLM\OFFSYS\ControlSet001\Enum\ACPI\QCOM1AC2\0 /v Driver /f >> %CFG%\pep3.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Enum\ACPI\QCOM1AC2\0 /v ConfigFlags /t REG_DWORD /d 0 /f >> %CFG%\pep3.log 2>&1
reg unload HKLM\OFFSYS >> %CFG%\pep3.log 2>&1
echo DONE >> %CFG%\pep3.log
wpeutil shutdown
