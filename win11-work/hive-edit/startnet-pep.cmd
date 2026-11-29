@echo off
set CFG=
for %%D in (C D E F G H I J) do (
  if exist %%D:\SYSTEM if not exist %%D:\Windows set CFG=%%D:
)
echo CFG=%CFG% > %CFG%\pep.log
reg load HKLM\OFFSYS %CFG%\SYSTEM >> %CFG%\pep.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Services\qcpep /v Start /t REG_DWORD /d 0 /f >> %CFG%\pep.log 2>&1
reg query HKLM\OFFSYS\ControlSet001\Services\qcpep /v Start >> %CFG%\pep.log 2>&1
reg unload HKLM\OFFSYS >> %CFG%\pep.log 2>&1
echo DONE >> %CFG%\pep.log
wpeutil shutdown
