@echo off
set CFG=
for %%D in (C D E F G H I J) do (
  if exist %%D:\BCD if not exist %%D:\Windows set CFG=%%D:
)
echo CFG=%CFG% > %CFG%\bcdts.log
bcdedit /store %CFG%\BCD /set {default} testsigning on >> %CFG%\bcdts.log 2>&1
bcdedit /store %CFG%\BCD /set {default} nointegritychecks on >> %CFG%\bcdts.log 2>&1
bcdedit /store %CFG%\BCD /enum {default} >> %CFG%\bcdts.log 2>&1
echo DONE >> %CFG%\bcdts.log
wpeutil shutdown
