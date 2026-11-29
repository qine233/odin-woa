@echo off
set WIN=
set CFG=
for %%D in (C D E F G H I J) do (
  if exist %%D:\Windows\System32\config\SYSTEM set WIN=%%D:
  if exist %%D:\.dst_marker set CFG=%%D:
)
echo WIN=%WIN% CFG=%CFG% > %CFG%\disp2.log
copy /Y %WIN%\Windows\System32\config\SYSTEM %CFG%\SYSTEM >> %CFG%\disp2.log 2>&1
reg load HKLM\OFFSYS %CFG%\SYSTEM >> %CFG%\disp2.log 2>&1
reg delete HKLM\OFFSYS\ControlSet001\Control\GraphicsDrivers\Configuration /f >> %CFG%\disp2.log 2>&1
reg delete HKLM\OFFSYS\ControlSet001\Control\GraphicsDrivers\Connectivity /f >> %CFG%\disp2.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Control\Power /v CsEnabled /t REG_DWORD /d 0 /f >> %CFG%\disp2.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Control\Power /v HibernateEnabled /t REG_DWORD /d 0 /f >> %CFG%\disp2.log 2>&1
reg add HKLM\OFFSYS\ControlSet001\Control\Power /v PlatformAoAcOverride /t REG_DWORD /d 0 /f >> %CFG%\disp2.log 2>&1
for %%P in (381b4222-f694-41f0-9685-ff5bb260df2e 8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c a1841308-3541-4fab-bc81-f71556f20b4a) do (
  reg add HKLM\OFFSYS\ControlSet001\Control\Power\User\PowerSchemes\%%P\7516b95f-f776-4464-8c53-06167f40cc99\3c0bc021-c8a8-4e07-a973-6b14cbcb2b7e /v ACSettingIndex /t REG_DWORD /d 0 /f >> %CFG%\disp2.log 2>&1
  reg add HKLM\OFFSYS\ControlSet001\Control\Power\User\PowerSchemes\%%P\7516b95f-f776-4464-8c53-06167f40cc99\3c0bc021-c8a8-4e07-a973-6b14cbcb2b7e /v DCSettingIndex /t REG_DWORD /d 0 /f >> %CFG%\disp2.log 2>&1
  reg add HKLM\OFFSYS\ControlSet001\Control\Power\User\PowerSchemes\%%P\238c9fa8-0aad-41ed-83f4-97be242c8f20\29f6c1db-86da-48c5-9fdb-f2b67b1f44da /v ACSettingIndex /t REG_DWORD /d 0 /f >> %CFG%\disp2.log 2>&1
  reg add HKLM\OFFSYS\ControlSet001\Control\Power\User\PowerSchemes\%%P\238c9fa8-0aad-41ed-83f4-97be242c8f20\29f6c1db-86da-48c5-9fdb-f2b67b1f44da /v DCSettingIndex /t REG_DWORD /d 0 /f >> %CFG%\disp2.log 2>&1
)
reg unload HKLM\OFFSYS >> %CFG%\disp2.log 2>&1
echo DONE >> %CFG%\disp2.log
wpeutil shutdown
