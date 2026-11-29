@echo off
wpeinit
set SRC_DRV=
for %%d in (C D E F G H I J K L M N O P Q R T U V Y Z) do (
  if exist %%d:\qc8350-drivers set SRC_DRV=%%d:
)

> X:\dp3.txt (
  echo select disk 1
  echo select partition 1
  echo assign letter=S
  echo select partition 2
  echo assign letter=W
  echo exit
)
diskpart /s X:\dp3.txt > X:\driver-inject3.log 2>&1

echo == Running Setup DISM /Add-Driver == >> X:\driver-inject3.log
X:\sources\dism.exe /Image:W:\ /ScratchDir:W:\Windows\Temp /Add-Driver /Driver:%SRC_DRV%\qc8350-drivers /Recurse /ForceUnsigned >> X:\driver-inject3.log 2>&1
echo DRIVER_RC=%ERRORLEVEL% >> X:\driver-inject3.log
if not "%ERRORLEVEL%"=="0" (
  echo == Trying system32 dism == >> X:\driver-inject3.log
  dism /Image:W:\ /ScratchDir:W:\Windows\Temp /Add-Driver /Driver:%SRC_DRV%\qc8350-drivers /Recurse /ForceUnsigned >> X:\driver-inject3.log 2>&1
  echo DRIVER_RC2=%ERRORLEVEL% >> X:\driver-inject3.log
)
echo == DISM LOG TAIL == >> X:\driver-inject3.log
more +1 X:\Windows\Logs\DISM\dism.log >> X:\driver-inject3.log 2>&1

copy /Y X:\driver-inject3.log S:\driver-inject3.log
wpeutil shutdown
