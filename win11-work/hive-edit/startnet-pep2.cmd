@echo off
set CFG=
for %%D in (C D E F G H I J) do (
  if exist %%D:\SYSTEM if not exist %%D:\Windows set CFG=%%D:
)
echo CFG=%CFG% > %CFG%\pep2.log
reg load HKLM\OFFSYS %CFG%\SYSTEM >> %CFG%\pep2.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Services\qcpep /v Start /t REG_DWORD /d 0 /f >> %CFG%\pep2.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Control\Power /v CsEnabled /t REG_DWORD /d 1 /f >> %CFG%\pep2.log 2>&1
reg delete HKLM\OFFSYS\ControlSet001\Control\Power /v PlatformAoAcOverride /f >> %CFG%\pep2.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Control\CrashControl /v DisplayParameters /t REG_DWORD /d 1 /f >> %CFG%\pep2.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Control\CrashControl /v AutoReboot /t REG_DWORD /d 0 /f >> %CFG%\pep2.log 2>&1
for /f "tokens=*" %%S in ('reg query HKLM\OFFSYS\ControlSet001\Services /k /f "qc" 2^>nul') do (
  for /f "tokens=3" %%V in ('reg query "%%S" /v Start 2^>nul ^| findstr /i "Start"') do echo %%S = %%V >> %CFG%\pep2.log
)
reg unload HKLM\OFFSYS >> %CFG%\pep2.log 2>&1
echo DONE >> %CFG%\pep2.log
wpeutil shutdown
