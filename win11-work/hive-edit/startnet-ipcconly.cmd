@echo off
set CFG=
for %%D in (C D E F G H I J) do (
  if exist %%D:\SYSTEM if not exist %%D:\Windows set CFG=%%D:
)
echo CFG=%CFG% > %CFG%\ipcconly.log
reg load HKLM\OFFSYS %CFG%\SYSTEM >> %CFG%\ipcconly.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Services\qcpep /v Start /t REG_DWORD /d 4 /f >> %CFG%\ipcconly.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Services\qcipcc /v Start /t REG_DWORD /d 0 /f >> %CFG%\ipcconly.log 2>&1
reg unload HKLM\OFFSYS >> %CFG%\ipcconly.log 2>&1
echo DONE >> %CFG%\ipcconly.log
wpeutil shutdown
