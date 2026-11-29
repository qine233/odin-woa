@echo off
set CFG=
for %%D in (C D E F G H) do if exist %%D:\loaddrv.exe set CFG=%%D:
echo CFG=%CFG% > %CFG%\pebcd.log
for %%D in (C D E F G H) do (
  if exist %%D:\EFI\Microsoft\Boot\BCD (
    echo FOUND_BCD=%%D:\EFI\Microsoft\Boot\BCD >> %CFG%\pebcd.log
    bcdedit /store %%D:\EFI\Microsoft\Boot\BCD /set {default} testsigning on >> %CFG%\pebcd.log 2>&1
    bcdedit /store %%D:\EFI\Microsoft\Boot\BCD /set {default} nointegritychecks on >> %CFG%\pebcd.log 2>&1
    bcdedit /store %%D:\EFI\Microsoft\Boot\BCD /enum {default} >> %CFG%\pebcd.log 2>&1
  )
)
wpeutil shutdown
