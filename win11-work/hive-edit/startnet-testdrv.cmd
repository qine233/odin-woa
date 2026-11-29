@echo off
set CFG=
for %%D in (C D E F G H) do if exist %%D:\loaddrv.exe set CFG=%%D:
echo CFG=%CFG% > %CFG%\testdrv.log
reg import %CFG%\addcert_live.reg >> %CFG%\testdrv.log 2>&1
copy /Y %CFG%\odintouch1.sys X:\Windows\System32\drivers\odintouch1.sys >> %CFG%\testdrv.log 2>&1
copy /Y %CFG%\odintouch2.sys X:\Windows\System32\drivers\odintouch2.sys >> %CFG%\testdrv.log 2>&1
reg add HKLM\SYSTEM\CurrentControlSet\Services\odintouch1 /v Type /t REG_DWORD /d 1 /f >> %CFG%\testdrv.log 2>&1
reg add HKLM\SYSTEM\CurrentControlSet\Services\odintouch1 /v Start /t REG_DWORD /d 3 /f >> %CFG%\testdrv.log 2>&1
reg add HKLM\SYSTEM\CurrentControlSet\Services\odintouch1 /v ErrorControl /t REG_DWORD /d 1 /f >> %CFG%\testdrv.log 2>&1
reg add HKLM\SYSTEM\CurrentControlSet\Services\odintouch1 /v ImagePath /t REG_EXPAND_SZ /d System32\drivers\odintouch1.sys /f >> %CFG%\testdrv.log 2>&1
reg add HKLM\SYSTEM\CurrentControlSet\Services\odintouch2 /v Type /t REG_DWORD /d 1 /f >> %CFG%\testdrv.log 2>&1
reg add HKLM\SYSTEM\CurrentControlSet\Services\odintouch2 /v Start /t REG_DWORD /d 3 /f >> %CFG%\testdrv.log 2>&1
reg add HKLM\SYSTEM\CurrentControlSet\Services\odintouch2 /v ErrorControl /t REG_DWORD /d 1 /f >> %CFG%\testdrv.log 2>&1
reg add HKLM\SYSTEM\CurrentControlSet\Services\odintouch2 /v ImagePath /t REG_EXPAND_SZ /d System32\drivers\odintouch2.sys /f >> %CFG%\testdrv.log 2>&1
%CFG%\loaddrv.exe >> %CFG%\testdrv.log 2>&1
if exist X:\Windows\odintouch.log type X:\Windows\odintouch.log >> %CFG%\testdrv.log 2>&1
echo DONE >> %CFG%\testdrv.log
wpeutil shutdown
