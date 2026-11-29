@echo off
set CFG=
for %%D in (C D E F G H I J) do (
  if exist %%D:\SYSTEM if not exist %%D:\Windows set CFG=%%D:
)
echo CFG=%CFG% > %CFG%\pep4.log
reg load HKLM\OFFSYS %CFG%\SYSTEM >> %CFG%\pep4.log 2>&1
reg query HKLM\OFFSYS\ControlSet001\Services\qcipcc\StartOverride >> %CFG%\pep4.log 2>&1
reg query HKLM\OFFSYS\ControlSet001\Services\qcpep\StartOverride >> %CFG%\pep4.log 2>&1
reg delete HKLM\OFFSYS\ControlSet001\Services\qcipcc\StartOverride /f >> %CFG%\pep4.log 2>&1
reg delete HKLM\OFFSYS\ControlSet001\Services\qcpep\StartOverride /f >> %CFG%\pep4.log 2>&1
reg unload HKLM\OFFSYS >> %CFG%\pep4.log 2>&1
echo DONE >> %CFG%\pep4.log
wpeutil shutdown
