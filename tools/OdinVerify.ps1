$ErrorActionPreference = 'Continue'
$O   = 'C:\gpu\lab'
New-Item -ItemType Directory -Force -Path $O | Out-Null
& shutdown.exe /r /t 240 /f 2>&1 | Out-Null
Start-Sleep -Seconds 8

$dev = 'ACPI\VEN_QCOM&DEV_1A36&SUBSYS_AND08350&REV_000F\0'
$sb = New-Object System.Text.StringBuilder
function A([string]$t) { [void]$sb.AppendLine($t) }

A '=== account / elevation ==='
try {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    A ('user=' + $id.Name + ' sid=' + $id.User.Value)
    $pr = New-Object Security.Principal.WindowsPrincipal($id)
    A ('IsInRole(Administrators)=' + $pr.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator))
    A ('is elevated (TokenElevationType)=' + $id.ImpersonationLevel)
} catch { A ('  <error: ' + $_.Exception.Message + '>') }
try { A ('groups: ' + ((whoami /groups) -join ' | ')) } catch { A '  whoami /groups <fail>' }
try { A ('fltmc=' + ((fltmc 2>&1) -join ' | ')) } catch { A '  fltmc <fail>' }

A ''
A '=== kmdod log ==='
if (Test-Path 'C:\Windows\odinkmdod.log') {
    A ('size=' + (Get-Item 'C:\Windows\odinkmdod.log').Length)
    A ((Get-Content 'C:\Windows\odinkmdod.log' -TotalCount 40) -join ' | ')
} else { A '<absent>' }

A ''
A '=== device ==='
$d = Get-PnpDevice -InstanceId $dev -ErrorAction SilentlyContinue
if ($d) { A ("Status=$($d.Status) Problem=$($d.Problem) ProblemCode=$($d.ProblemCode) Class=$($d.Class)") } else { A '<no device>' }
foreach ($k in @('DEVPKEY_Device_ProblemCode','DEVPKEY_Device_ProblemStatus','DEVPKEY_Device_DriverDesc','DEVPKEY_Device_Service','DEVPKEY_Device_DriverVersion')) {
    A ($k + ' = ' + (Get-PnpDeviceProperty -InstanceId $dev -KeyName $k -ErrorAction SilentlyContinue).Data)
}

A ''
A '=== displays / adapter ==='
try {
    Get-CimInstance -Namespace root\wmi -ClassName WmiMonitorID -ErrorAction Stop | ForEach-Object {
        A ('monitor: ' + ($_.InstanceName))
    }
} catch { A '  WmiMonitorID <none>' }
try {
    Get-CimInstance -ClassName Win32_VideoController -ErrorAction Stop | ForEach-Object {
        A ("adapter: $($_.Name) | drv=$($_.DriverVersion) | status=$($_.Status) | cfgmgr=$($_.ConfigManagerErrorCode)")
    }
} catch { A '  Win32_VideoController <none>' }

A ''
A '=== brightness control path ==='
try {
    $b = Get-CimInstance -Namespace root\wmi -ClassName WmiMonitorBrightness -ErrorAction Stop
    A ("WmiMonitorBrightness: current=$($b.CurrentBrightness) levels=$($b.Level) instance=$($b.InstanceName)")
} catch { A ('WmiMonitorBrightness <error: ' + $_.Exception.Message + '>') }
try {
    $m = Get-CimInstance -Namespace root\wmi -ClassName WmiMonitorBrightnessMethods -ErrorAction Stop
    A ("WmiMonitorBrightnessMethods: count=$(@($m).Count)")
    $m | ForEach-Object { Invoke-CimMethod -InputObject $_ -MethodName WmiSetBrightness -Arguments @{Timeout=0; Brightness=[byte]60} | Out-Null }
    Start-Sleep -Milliseconds 700
    $b2 = Get-CimInstance -Namespace root\wmi -ClassName WmiMonitorBrightness -ErrorAction Stop
    A ("after set 60 -> current=$($b2.CurrentBrightness)")
} catch { A ('WmiMonitorBrightnessMethods <error: ' + $_.Exception.Message + '>') }
try {
    A ('brightness via WMI class: ' + (Get-CimInstance -Namespace root\wmi -ClassName WmiMonitorBrightness -ErrorAction SilentlyContinue | Measure-Object).Count)
} catch {}

A ''
A '=== Kernel-PnP 219 newest 4 ==='
try {
    Get-WinEvent -FilterHashtable @{LogName='System'; ProviderName='Microsoft-Windows-Kernel-PnP'; Id=219} -MaxEvents 4 -ErrorAction Stop | ForEach-Object {
        A ('[' + $_.TimeCreated.ToString('HH:mm:ss') + '] ' + ($_.Message -replace "`r`n", ' | '))
    }
} catch { A '  <none>' }

A ''
A '=== SCM odin/QCDX (last 40) ==='
try {
    Get-WinEvent -FilterHashtable @{LogName='System'; ProviderName='Service Control Manager'} -MaxEvents 60 -ErrorAction Stop | ForEach-Object {
        $m = ($_.Message -replace "`r`n", ' | ')
        if ($m -match 'odin|QCDX') { A ('[id=' + $_.Id + '][' + $_.TimeCreated.ToString('HH:mm:ss') + '] ' + $m) }
    }
} catch { A '  <none>' }

A ''
A '=== registry markers ==='
try {
    $p = Get-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Services\QCDX\Parameters' -ErrorAction Stop
    foreach ($n in @('S0_Entry','S1_DxgkInit','S2_StartDevice','S2_PanelOn','M_DdiAdd','M_DdiAddOK','M_DdiStart','M_DdiRemove','BlTest','BlLevel','LastBl')) {
        $v = $p.$n
        if ($null -eq $v) { A "$n = <absent>" } else { A ("{0} = 0x{1:X8}" -f $n, [uint32]$v) }
    }
} catch { A '  <cannot read>' }

A ''
A '=== drivers dir odin files ==='
try {
    Get-ChildItem 'C:\Windows\System32\drivers\odin*' -ErrorAction Stop | ForEach-Object {
        A ($_.Name + ' ' + $_.Length + ' ' + $_.LastWriteTime.ToString('MM-dd HH:mm'))
    }
} catch { A '  <none>' }

A ''
A ('probe-at ' + (Get-Date -Format o))
[System.IO.File]::WriteAllText((Join-Path $O '10_probe.txt'), $sb.ToString(), [System.Text.Encoding]::UTF8)
[System.IO.File]::WriteAllText((Join-Path $O 'stamp.txt'), [string](Get-Date -Format o))
Start-Sleep -Seconds 8
& shutdown.exe /a 2>&1 | Out-Null
& shutdown.exe /r /t 5 /f
