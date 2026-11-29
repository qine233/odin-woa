@echo off
set CFG=
for %%D in (C D E F G H I J) do (
  if exist %%D:\SYSTEM.tp set CFG=%%D:
)
echo CFG=%CFG% > %CFG%\tp.log
reg load HKLM\OFFSYS %CFG%\SYSTEM.tp >> %CFG%\tp.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Services\qcpep /v Start /t REG_DWORD /d 3 /f >> %CFG%\tp.log 2>&1
reg delete HKLM\OFFSYS\ControlSet001\Services\qcpep\StartOverride /f >> %CFG%\tp.log 2>&1
reg query HKLM\OFFSYS\ControlSet001\Services\qcpep /v Start >> %CFG%\tp.log 2>&1
reg query HKLM\OFFSYS\ControlSet001\Services\odintouch /v Start >> %CFG%\tp.log 2>&1
reg unload HKLM\OFFSYS >> %CFG%\tp.log 2>&1
echo DONE >> %CFG%\tp.log
wpeutil shutdown
