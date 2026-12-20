$ErrorActionPreference = 'Continue'
$O   = 'C:\gpu\lab'
New-Item -ItemType Directory -Force -Path $O | Out-Null
& shutdown.exe /r /t 240 /f 2>&1 | Out-Null
Start-Sleep -Seconds 8

$dev = 'ACPI\VEN_QCOM&DEV_1A36&SUBSYS_AND08350&REV_000F\0'
$sb = New-Object System.Text.StringBuilder
function A([string]$t) { [void]$sb.AppendLine($t) }

A '=== kmdod log presence ==='
if (Test-Path 'C:\Windows\odinkmdod.log') {
    A ('size=' + (Get-Item 'C:\Windows\odinkmdod.log').Length)
    A ((Get-Content 'C:\Windows\odinkmdod.log' -TotalCount 30) -join ' | ')
} else { A '<absent>' }

A ''
A '=== device ==='
$d = Get-PnpDevice -InstanceId $dev -ErrorAction SilentlyContinue
if ($d) { A ("Status=$($d.Status) Problem=$($d.Problem) Class=$($d.Class)") } else { A '<no device>' }
foreach ($k in @('DEVPKEY_Device_ProblemCode','DEVPKEY_Device_ProblemStatus','DEVPKEY_Device_DriverDesc','DEVPKEY_Device_Service','DEVPKEY_Device_DriverVersion','DEVPKEY_Device_ConfigFlags')) {
    A ($k + ' = ' + (Get-PnpDeviceProperty -InstanceId $dev -KeyName $k -ErrorAction SilentlyContinue).Data)
}

A ''
A '=== Kernel-PnP 219 newest 6 ==='
try {
    Get-WinEvent -FilterHashtable @{LogName='System'; ProviderName='Microsoft-Windows-Kernel-PnP'; Id=219} -MaxEvents 6 -ErrorAction Stop | ForEach-Object {
        A ('[' + $_.TimeCreated.ToString('HH:mm:ss') + '] ' + ($_.Message -replace "`r`n", ' | '))
    }
} catch { A '  <none>' }

A ''
A '=== Kernel-PnP newest any-id 6 ==='
try {
    Get-WinEvent -FilterHashtable @{LogName='System'; ProviderName='Microsoft-Windows-Kernel-PnP'} -MaxEvents 6 -ErrorAction Stop | ForEach-Object {
        A ('[id=' + $_.Id + '][' + $_.TimeCreated.ToString('HH:mm:ss') + '] ' + ($_.Message -replace "`r`n", ' | '))
    }
} catch { A '  <none>' }

A ''
A '=== CodeIntegrity latest 12 ==='
try {
    Get-WinEvent -LogName 'Microsoft-Windows-CodeIntegrity/Operational' -MaxEvents 12 -ErrorAction Stop | ForEach-Object {
        $m = ($_.Message -replace "`r`n", ' | ')
        if ($m.Length -gt 300) { $m = $m.Substring(0, 300) }
        A ('[id=' + $_.Id + '][' + $_.TimeCreated.ToString('HH:mm:ss') + '] ' + $m)
    }
} catch { A '  <none: ' + $_.Exception.Message + '>' }

A ''
A '=== SCM 7026 / 7000 (odin only) ==='
try {
    Get-WinEvent -FilterHashtable @{LogName='System'; ProviderName='Service Control Manager'} -MaxEvents 40 -ErrorAction Stop | ForEach-Object {
        $m = ($_.Message -replace "`r`n", ' | ')
        if ($m -match 'odin|QCDX') { A ('[id=' + $_.Id + '][' + $_.TimeCreated.ToString('HH:mm:ss') + '] ' + $m) }
    }
} catch { A '  <none>' }

A ''
A '=== registry markers ==='
try {
    $p = Get-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Services\QCDX\Parameters' -ErrorAction Stop
    foreach ($n in @('S0_Entry','S0_ProbeDone','S0_ModMask','S0_LdHello','S0_LdQcdx','S1_DxgkInit','S2_StartDevice')) {
        $v = $p.$n
        if ($null -eq $v) { A "$n = <absent>" } else { A ("{0} = 0x{1:X8}" -f $n, [uint32]$v) }
    }
} catch { A '  <cannot read>' }

A ''
A '=== drivers dir odin files ==='
try {
    Get-ChildItem 'C:\Windows\System32\drivers\odin*.sys','C:\Windows\System32\drivers\odin*.stage1' -ErrorAction Stop | ForEach-Object {
        A ($_.Name + ' ' + $_.Length + ' ' + $_.LastWriteTime.ToString('MM-dd HH:mm'))
    }
} catch { A '  <none>' }

[System.IO.File]::WriteAllText((Join-Path $O '10_probe.txt'), $sb.ToString(), [System.Text.Encoding]::UTF8)
& shutdown.exe /a 2>&1 | Out-Null
& shutdown.exe /r /t 3 /f
