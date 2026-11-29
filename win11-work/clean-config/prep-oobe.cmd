@echo off
set WIN=
set CFG=
for %%D in (C D E F G H I J) do (
  if exist %%D:\Windows\System32\config\SYSTEM set WIN=%%D:
  if exist %%D:\Unattend.xml set CFG=%%D:
)
echo WIN=%WIN% CFG=%CFG% > %CFG%\prep.log
if not exist %WIN%\Windows\Panther mkdir %WIN%\Windows\Panther
copy /Y %CFG%\Unattend.xml %WIN%\Windows\Panther\Unattend.xml >> %CFG%\prep.log 2>&1

reg load HKLM\OFFSYS %WIN%\Windows\System32\config\SYSTEM >> %CFG%\prep.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Control\CrashControl /v DisplayParameters /t REG_DWORD /d 1 /f >> %CFG%\prep.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Control\CrashControl /v AutoReboot /t REG_DWORD /d 0 /f >> %CFG%\prep.log 2>&1
for %%S in (qcpep qcpil qckmbam qcpmic qcpmgpio QcTrEE qcsyscache qcppx QcUsbFnSSFilter ufnserialclass) do (
  reg query HKLM\OFFSYS\ControlSet001\Services\%%S /v Start >nul 2>&1
  if not errorlevel 1 (
    reg add HKLM\OFFSYS\ControlSet001\Services\%%S /v Start /t REG_DWORD /d 4 /f >> %CFG%\prep.log 2>&1
    echo DISABLED %%S >> %CFG%\prep.log
  )
)
reg unload HKLM\OFFSYS >> %CFG%\prep.log 2>&1

for /D %%F in (%WIN%\Windows\System32\DriverStore\FileRepository\qcpep* %WIN%\Windows\System32\DriverStore\FileRepository\qcpil* %WIN%\Windows\System32\DriverStore\FileRepository\qckmbam*) do (
  ren "%%F" "%%~nxF.bak" >> %CFG%\prep.log 2>&1
)
echo PREP_DONE >> %CFG%\prep.log
wpeutil shutdown
