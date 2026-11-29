@echo off
set CFG=
for %%D in (C D E F G H I J) do (
  if exist %%D:\SYSTEM if not exist %%D:\Windows set CFG=%%D:
)
echo CFG=%CFG% > %CFG%\pep5.log
reg load HKLM\OFFSYS %CFG%\SYSTEM >> %CFG%\pep5.log 2>&1

for /f "tokens=*" %%K in ('reg query HKLM\OFFSYS\ControlSet001\Control\Class\{4d36e97d-e325-11ce-bfc1-08002be10318} /s /f "DisableBWMonBusDCVS" 2^>nul ^| findstr /i "HKEY_"') do (
  echo FOUND_KEY=%%K >> %CFG%\pep5.log
  reg add "%%K" /v EnableProcessorManagement /t REG_DWORD /d 0 /f >> %CFG%\pep5.log 2>&1
  reg add "%%K" /v DisableCpuVdd /t REG_DWORD /d 1 /f >> %CFG%\pep5.log 2>&1
  reg add "%%K" /v DisableSystemLPM /t REG_DWORD /d 1 /f >> %CFG%\pep5.log 2>&1
  reg add "%%K" /v DisableIdleCallbacks /t REG_DWORD /d 1 /f >> %CFG%\pep5.log 2>&1
  reg add "%%K" /v DisableL2Collapse /t REG_DWORD /d 1 /f >> %CFG%\pep5.log 2>&1
  reg add "%%K" /v DisableL2GDHS /t REG_DWORD /d 1 /f >> %CFG%\pep5.log 2>&1
  reg add "%%K" /v DisableL2Ret /t REG_DWORD /d 1 /f >> %CFG%\pep5.log 2>&1
  reg add "%%K" /v DisableCCI /t REG_DWORD /d 1 /f >> %CFG%\pep5.log 2>&1
  reg add "%%K" /v DisableBWMonBusDCVS /t REG_DWORD /d 1 /f >> %CFG%\pep5.log 2>&1
  reg add "%%K" /v DisablePCE /t REG_DWORD /d 1 /f >> %CFG%\pep5.log 2>&1
  reg add "%%K" /v DisableAVS /t REG_DWORD /d 1 /f >> %CFG%\pep5.log 2>&1
  reg add "%%K" /v CprFlags /t REG_DWORD /d 0 /f >> %CFG%\pep5.log 2>&1
)

reg unload HKLM\OFFSYS >> %CFG%\pep5.log 2>&1
echo DONE >> %CFG%\pep5.log
wpeutil shutdown
