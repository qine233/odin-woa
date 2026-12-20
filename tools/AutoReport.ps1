# Odin auto-report: runs at logon in case the box dies before we can poke it.
$ErrorActionPreference = 'SilentlyContinue'
$log = 'C:\gpu\auto_report.txt'
$out = New-Object System.Collections.ArrayList

function Add-Section($title) {
    [void]$out.Add("")
    [void]$out.Add("=== $title ===")
}

[void]$out.Add("ODIN AUTO REPORT  " + (Get-Date -Format o))

Add-Section "display class devices"
$out.AddRange(@(Get-PnpDevice -Class Display | Select-Object Status, Problem, ProblemDescription, FriendlyName, InstanceId | Format-List | Out-String))

Add-Section "MONITOR class devices"
$out.AddRange(@(Get-PnpDevice -Class Monitor | Select-Object Status, Problem, FriendlyName, InstanceId | Format-List | Out-String))

Add-Section "Enum\DISPLAY children (the panel identity Windows built)"
$droot = 'HKLM:\SYSTEM\CurrentControlSet\Enum\DISPLAY'
Get-ChildItem $droot | ForEach-Object {
    $man = $_.PSChildName
    Get-ChildItem $_.PSPath | ForEach-Object {
        $p = Get-ItemProperty $_.PSPath
        [void]$out.Add(("DISPLAY\{0}\{1}  Desc={2}  Mfg={3}  Driver={4}" -f $man, $_.PSChildName, $p.DeviceDesc, $p.Mfg, $p.Driver))
    }
}
foreach ($v in 'EDID','MonitorID','HardwareID') {
    Get-ChildItem $droot -Recurse | ForEach-Object {
        $p = Get-ItemProperty $_.PSPath
        if ($p.PSObject.Properties.Name -contains $v) {
            [void]$out.Add(($_.Name + " " + $v + " = " + ([string]::Join(',', @($p.$v)))))
        }
    }
}

Add-Section "monitor class registry (Brightness policy node => slider)"
$croot = 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e96e-e325-11ce-bfc1-08002be10318}'
Get-ChildItem $croot | ForEach-Object {
    $p = Get-ItemProperty $_.PSPath
    [void]$out.Add(("{0}  Desc={1}  MatchingDeviceId={2}  MaxResolution={3}" -f $_.PSChildName, $p.DriverDesc, $p.MatchingDeviceId, $p.MaxResolution))
    if (Test-Path ($_.PSPath + '\Brightness')) {
        $b = Get-ItemProperty ($_.PSPath + '\Brightness')
        [void]$out.Add(("   BRIGHTNESS NODE: AC={0} DC={1}" -f $b.ACSettingIndex, $b.DCSettingIndex))
    } else {
        [void]$out.Add("   (no Brightness node)")
    }
}

Add-Section "brightness WMI (what the Settings slider binds to)"
$mb = Get-CimInstance -Namespace root\wmi -ClassName WmiMonitorBrightness
if ($mb) {
    foreach ($m in $mb) {
        [void]$out.Add(("WmiMonitorBrightness: Instance={0} Active={1} Current={2} Levels={3}" -f $m.InstanceName, $m.Active, $m.CurrentBrightness, ([string]::Join(',', @($m.Level)))))
    }
} else {
    [void]$out.Add("WmiMonitorBrightness: MISSING")
}
$mm = Get-CimInstance -Namespace root\wmi -ClassName WmiMonitorBrightnessMethods
if ($mm) {
    foreach ($m in $mm) { [void]$out.Add("WmiMonitorBrightnessMethods: Instance=" + $m.InstanceName) }
} else {
    [void]$out.Add("WmiMonitorBrightnessMethods: MISSING")
}
$cp = Get-CimInstance -Namespace root\wmi -ClassName WmiMonitorConnectionParams
if ($cp) {
    foreach ($c in $cp) { [void]$out.Add(("WmiMonitorConnectionParams: {0} VideoOutputTechnology={1} (1=other 0x80000000=internal)" -f $c.InstanceName, $c.VideoOutputTechnology)) }
}

Add-Section "LIVE brightness test via WMI (proves OS->driver->panel path)"
if ($mm) {
    try {
        $before = (Get-CimInstance -Namespace root\wmi -ClassName WmiMonitorBrightness).CurrentBrightness
        [void]$out.Add("before = $before")
        Invoke-CimMethod -InputObject $mm[0] -MethodName WmiSetBrightness -Arguments @{ Timeout = 0; Brightness = [byte]30 } | Out-Null
        Start-Sleep -Seconds 4
        $mid = (Get-CimInstance -Namespace root\wmi -ClassName WmiMonitorBrightness).CurrentBrightness
        [void]$out.Add("after set 30 = $mid")
        Invoke-CimMethod -InputObject $mm[0] -MethodName WmiSetBrightness -Arguments @{ Timeout = 0; Brightness = [byte]100 } | Out-Null
        Start-Sleep -Seconds 2
        $end = (Get-CimInstance -Namespace root\wmi -ClassName WmiMonitorBrightness).CurrentBrightness
        [void]$out.Add("after set 100 = $end")
        [void]$out.Add("LIVE_TEST=" + $(if ($mid -eq 30) { 'WORKING' } else { 'FAILED' }))
    } catch {
        [void]$out.Add("LIVE_TEST threw: " + $_.Exception.Message)
    }
} else {
    [void]$out.Add("LIVE_TEST=SKIPPED (no WmiMonitorBrightnessMethods)")
}

Add-Section "system type"
$cs = Get-CimInstance Win32_ComputerSystem
[void]$out.Add("PCSystemType = " + $cs.PCSystemType + "   (2 = Mobile, which is what enables the slider)")

Add-Section "video controller"
$out.AddRange(@(Get-CimInstance Win32_VideoController | Select-Object Name, VideoModeDescription, CurrentHorizontalResolution, CurrentVerticalResolution, DriverVersion, DriverDate, Status | Format-List | Out-String))

Add-Section "services"
foreach ($s in 'odinhello','odinKmdod','qcdxkm8350') {
    $out.Add("--- $s")
    $out.AddRange(@(sc.exe query $s 2>&1 | Out-String))
}

Add-Section "gpu device registry Service value"
$dev = 'HKLM:\SYSTEM\CurrentControlSet\Enum\ACPI\VEN_QCOM&DEV_1A36'
Get-ChildItem $dev | ForEach-Object {
    $p = Get-ItemProperty $_.PSPath
    $out.Add($_.PSChildName + "  Service=" + $p.Service + "  ServiceOld=" + $p.ServiceOld + "  ConfigFlags=" + $p.ConfigFlags + "  Driver=" + $p.Driver)
}

Add-Section "odin track values (driver wrote these)"
foreach ($kp in 'HKLM:\SYSTEM\CurrentControlSet\Services\QCDX\Parameters',
                'HKLM:\SYSTEM\CurrentControlSet\Services\QCDX') {
    $out.Add("--- $kp")
    if (Test-Path $kp) {
        $p = Get-ItemProperty $kp
        foreach ($n in $p.PSObject.Properties) {
            if ($n.Name -notlike 'PS*') { $out.Add(("  {0} = {1} (0x{1:X})" -f $n.Name, $n.Value)) }
        }
    } else { $out.Add("  (missing)") }
}

Add-Section "code integrity (last 12)"
$out.AddRange(@(Get-WinEvent -LogName 'Microsoft-Windows-CodeIntegrity/Operational' -MaxEvents 12 |
    Select-Object TimeCreated, Id, LevelDisplayName, Message | Format-List | Out-String))

Add-Section "system errors (last 25 min)"
$out.AddRange(@(Get-WinEvent -FilterHashtable @{LogName='System'; StartTime=(Get-Date).AddMinutes(-25)} -MaxEvents 30 |
    Where-Object { $_.LevelDisplayName -ne 'Information' } |
    Select-Object TimeCreated, Id, ProviderName, Message | Format-List | Out-String))

Add-Section "boot ok"
[void]$out.Add("reached end of report")

$out -join "`r`n" | Out-File -FilePath $log -Encoding utf8
