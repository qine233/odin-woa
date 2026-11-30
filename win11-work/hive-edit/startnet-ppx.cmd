@echo off
set CFG=
for %%D in (C D E F G H I J) do (
  if exist %%D:\SYSTEM.ppx set CFG=%%D:
)
echo CFG=%CFG% > %CFG%\ppx.log
reg load HKLM\OFFSYS %CFG%\SYSTEM.ppx >> %CFG%\ppx.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Services\qcppx /v Start /t REG_DWORD /d 3 /f >> %CFG%\ppx.log 2>&1
reg delete HKLM\OFFSYS\ControlSet001\Services\qcppx\StartOverride /f >> %CFG%\ppx.log 2>&1
reg query HKLM\OFFSYS\ControlSet001\Services\qcppx /v Start >> %CFG%\ppx.log 2>&1
reg unload HKLM\OFFSYS >> %CFG%\ppx.log 2>&1
echo DONE >> %CFG%\ppx.log
wpeutil shutdown
