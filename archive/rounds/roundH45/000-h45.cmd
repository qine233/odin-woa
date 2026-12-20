@echo off
rem Round H45: odinpep v17c IRQL-safe PoFx PEP plugin + discrete perf states; pwrdiag + peplog only
rem No power-off/reset helper; device stays in Windows
mountvol S: /s >nul 2>&1
if not exist C:\woa-diag\h45 mkdir C:\woa-diag\h45
del /q C:\woa-diag\h45\*.txt >nul 2>&1
echo boot_start %DATE% %TIME% > C:\woa-diag\h45\status.txt
set w=0
:waitloop
tasklist /fi "imagename eq dwm.exe" 2>nul | find /i "dwm.exe" >nul
if errorlevel 1 goto :waitnext
tasklist /fi "imagename eq explorer.exe" 2>nul | find /i "explorer.exe" >nul
if not errorlevel 1 goto :ready
:waitnext
ping -n 2 127.0.0.1 >nul
set /a w+=1
if %w% lss 30 goto :waitloop
:ready
echo ready %DATE% %TIME% w=%w% >> C:\woa-diag\h45\status.txt
echo pwr_begin %DATE% %TIME% >> C:\woa-diag\h45\status.txt
if exist C:\woa-diag\h44\pwrdiag.exe C:\woa-diag\h44\pwrdiag.exe > C:\woa-diag\h45\pwrdiag.txt 2>&1
echo pwrdiag_rc=%ERRORLEVEL% %DATE% %TIME% >> C:\woa-diag\h45\status.txt
echo pep_begin %DATE% %TIME% >> C:\woa-diag\h45\status.txt
if exist C:\woa-diag\h44\peplog.exe C:\woa-diag\h44\peplog.exe > C:\woa-diag\h45\peplog.txt 2>&1
echo peplog_rc=%ERRORLEVEL% %DATE% %TIME% >> C:\woa-diag\h45\status.txt
reg query "HKLM\SYSTEM\CurrentControlSet\Control\Processor" /s > C:\woa-diag\h45\regproc.txt 2>&1
exit /b 0
