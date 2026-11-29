@echo off
set SRC=
set DST=
for %%D in (C D E F G H I J) do (
  if exist %%D:\Windows\System32\config\SYSTEM set SRC=%%D:
  if exist %%D:\.dst_marker set DST=%%D:
)
echo SRC=%SRC% DST=%DST% > %DST%\extract.log
copy /Y %SRC%\Windows\System32\config\SYSTEM %DST%\SYSTEM >> %DST%\extract.log 2>&1
copy /Y %SRC%\Windows\System32\config\SOFTWARE %DST%\SOFTWARE >> %DST%\extract.log 2>&1
copy /Y %SRC%\Windows\System32\config\DRIVERS %DST%\DRIVERS >> %DST%\extract.log 2>&1
copy /Y %SRC%\Windows\System32\config\SAM %DST%\SAM >> %DST%\extract.log 2>&1
copy /Y %SRC%\Windows\System32\config\SECURITY %DST%\SECURITY >> %DST%\extract.log 2>&1
copy /Y %SRC%\Windows\System32\config\DEFAULT %DST%\DEFAULT >> %DST%\extract.log 2>&1

reg load HKLM\OFFSYS %DST%\SYSTEM >> %DST%\extract.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Control\CrashControl /v DisplayParameters /t REG_DWORD /d 1 /f >> %DST%\extract.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Control\CrashControl /v AutoReboot /t REG_DWORD /d 0 /f >> %DST%\extract.log 2>&1
for %%S in (qcpep qcpil qckmbam qcpmic qcpmgpio QcTrEE qcsyscache qcppx QcUsbFnSSFilter ufnserialclass) do (
  reg query HKLM\OFFSYS\ControlSet001\Services\%%S /v Start >nul 2>&1
  if not errorlevel 1 (
    reg add HKLM\OFFSYS\ControlSet001\Services\%%S /v Start /t REG_DWORD /d 4 /f >> %DST%\extract.log 2>&1
    echo DISABLED %%S >> %DST%\extract.log
  )
)
reg unload HKLM\OFFSYS >> %DST%\extract.log 2>&1
echo DONE >> %DST%\extract.log
wpeutil shutdown
