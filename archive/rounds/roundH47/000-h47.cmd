@echo off
rem Round H47: odinpep v17e (v17c + live kernel log thread, FILE_OVERWRITE_IF fix)
rem No power-off/reset helper; device stays in Windows
mountvol S: /s >nul 2>&1
if not exist C:\woa-diag\h47 mkdir C:\woa-diag\h47
del /q C:\woa-diag\h47\*.txt >nul 2>&1
echo boot_start %DATE% %TIME% > C:\woa-diag\h47\status.txt
if exist C:\woa-diag\peplog_h47.txt (echo peplog_present %DATE% %TIME% >> C:\woa-diag\h47\status.txt) else (echo peplog_absent %DATE% %TIME% >> C:\woa-diag\h47\status.txt)
set w=0
:waitloop
tasklist /fi "imagename eq dwm.exe" 2>nul | find /i "dwm.exe" >nul
if errorlevel 1 goto :waitnext
tasklist /fi "imagename eq explorer.exe" 2>nul | find /i "explorer.exe" >nul
if not errorlevel 1 goto :ready
:waitnext
ping -n 2 127.0.0.1 >nul
set /a w+=1
if %w% lss 45 goto :waitloop
:ready
echo ready %DATE% %TIME% w=%w% >> C:\woa-diag\h47\status.txt
echo pwr_begin %DATE% %TIME% >> C:\woa-diag\h47\status.txt
if exist C:\woa-diag\h44\pwrdiag.exe C:\woa-diag\h44\pwrdiag.exe > C:\woa-diag\h47\pwrdiag.txt 2>&1
echo pwrdiag_rc=%ERRORLEVEL% %DATE% %TIME% >> C:\woa-diag\h47\status.txt
echo pep_begin %DATE% %TIME% >> C:\woa-diag\h47\status.txt
if exist C:\woa-diag\h44\peplog.exe C:\woa-diag\h44\peplog.exe > C:\woa-diag\h47\peplog.txt 2>&1
echo peplog_rc=%ERRORLEVEL% %DATE% %TIME% >> C:\woa-diag\h47\status.txt
reg query "HKLM\SYSTEM\CurrentControlSet\Control\Processor" /s > C:\woa-diag\h47\regproc.txt 2>&1
reg query "HKLM\SYSTEM\CurrentControlSet\Services\Q2qA660Pnp\Parameters" > C:\woa-diag\h47\regq2q.txt 2>&1
if exist C:\woa-diag\peplog_h47.txt copy /y C:\woa-diag\peplog_h47.txt C:\woa-diag\h47\peplog_live_snapshot.txt >nul 2>&1
if exist C:\Windows\System32\LogFiles\peplog_h47.txt copy /y C:\Windows\System32\LogFiles\peplog_h47.txt C:\woa-diag\h47\peplog_logfiles_snapshot.txt >nul 2>&1
exit /b 0
