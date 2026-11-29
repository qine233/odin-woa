@echo off
set CFG=
for %%D in (C D E F G H I J) do (
  if exist %%D:\SYSTEM if not exist %%D:\Windows set CFG=%%D:
)
echo CFG=%CFG% > %CFG%\touch.log
reg load HKLM\OFFSYS %CFG%\SYSTEM >> %CFG%\touch.log 2>&1

reg add HKLM\OFFSYS\ControlSet001\Services\odintouch /v Type /t REG_DWORD /d 1 /f >> %CFG%\touch.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Services\odintouch /v Start /t REG_DWORD /d 3 /f >> %CFG%\touch.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Services\odintouch /v ErrorControl /t REG_DWORD /d 1 /f >> %CFG%\touch.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Services\odintouch /v ImagePath /t REG_EXPAND_SZ /d System32\drivers\odintouch.sys /f >> %CFG%\touch.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Services\odintouch /v DisplayName /t REG_SZ /d "Odin ST FTS SPI Touch Driver" /f >> %CFG%\touch.log 2>&1

reg add HKLM\OFFSYS\ControlSet001\Enum\ACPI\ODIN0001\0 /v Service /t REG_SZ /d odintouch /f >> %CFG%\touch.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Enum\ACPI\ODIN0001\0 /v Class /t REG_SZ /d HIDClass /f >> %CFG%\touch.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Enum\ACPI\ODIN0001\0 /v ClassGUID /t REG_SZ /d {745a17a0-74d3-11d0-b6fe-00a0c90f57da} /f >> %CFG%\touch.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Enum\ACPI\ODIN0001\0 /v ConfigFlags /t REG_DWORD /d 0 /f >> %CFG%\touch.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Enum\ACPI\ODIN0001\0 /v DeviceDesc /t REG_SZ /d "Xiaomi MIX 4 ST FTS Touchscreen" /f >> %CFG%\touch.log 2>&1

reg unload HKLM\OFFSYS >> %CFG%\touch.log 2>&1
echo DONE >> %CFG%\touch.log
wpeutil shutdown
