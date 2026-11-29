@echo off
set CFG=
for %%D in (C D E F G H I J) do (
  if exist %%D:\SOFTWARE if not exist %%D:\Windows set CFG=%%D:
)
echo CFG=%CFG% > %CFG%\cert.log
reg load HKLM\OFFSW %CFG%\SOFTWARE >> %CFG%\cert.log 2>&1
reg import %CFG%\addcert.reg >> %CFG%\cert.log 2>&1
reg unload HKLM\OFFSW >> %CFG%\cert.log 2>&1
echo DONE >> %CFG%\cert.log
wpeutil shutdown
