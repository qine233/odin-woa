# devstat3.ps1 -- m23: environment snapshot for the Adreno devnode.
#   (devstat2.ps1 死于笔误：函数名 Try 是 PowerShell 保留字 -> ParserError,
#    所以整份脚本一行都没跑。这里改名 Show 并加 STEP 标记。)
# Every section starts with a STEP line so a truncated run still says where it died.
$ErrorActionPreference = 'SilentlyContinue'
$log = 'C:\mesa\devstat.txt'
function W($t) { ($t -as [string]) | Out-File -FilePath $log -Append -Encoding ascii }
function Show($label, $sb) {
    W ('STEP ' + $label)
    try { & $sb } catch { W ('  EXC ' + $_.Exception.Message) }
}
$gpuId = 'ACPI\VEN_QCOM&DEV_1A36&SUBSYS_AND08350&REV_000F\0'

'DEVPROBE3 ' + (Get-Date -Format 'o') | Out-File -FilePath $log -Encoding ascii

Show 'memory' {
    $cs = Get-CimInstance Win32_ComputerSystem
    $os = Get-CimInstance Win32_OperatingSystem
    if ($cs) { W ('  TotalPhysicalMemory=' + $cs.TotalPhysicalMemory + ' (' + [math]::Round($cs.TotalPhysicalMemory / 1GB, 2) + ' GiB)') }
    if ($os) { W ('  TotalVisibleKB=' + $os.TotalVisibleMemorySize + ' FreePhysicalKB=' + $os.FreePhysicalMemory) }
    $pa = Get-CimInstance Win32_PhysicalMemoryArray
    foreach ($m in @($pa)) { if ($m) { W ('  PhysMemArray MaxCapacityEx=' + $m.MaxCapacityEx + ' slots=' + $m.MemoryDevices) } }
}

Show 'video' {
    foreach ($v in @(Get-CimInstance Win32_VideoController)) {
        W ('  ' + $v.Name + ' | status=' + $v.Status + ' | cfgErr=' + $v.ConfigManagerErrorCode +
           ' | drv=' + $v.DriverVersion + ' | id=' + $v.PNPDeviceID)
    }
}

Show 'pnputil-enum' {
    pnputil /enum-devices /instanceid $gpuId 2>&1 | ForEach-Object { W ('  ' + $_) }
}

Show 'pnputil-resources' {
    pnputil /enum-devices /resources /instanceid $gpuId 2>&1 | ForEach-Object { W ('  ' + $_) }
}

Show 'dxg-events' {
    Get-WinEvent -LogName 'Microsoft-Windows-DxgKrnl-Admin' -MaxEvents 4 |
        ForEach-Object { W ('  [' + $_.TimeCreated.ToString('HH:mm:ss') + '] id=' + $_.Id + ' :: ' + ($_.Message -replace "`r?`n", ' ')) }
}

Show 'display-devices' {
    foreach ($d in @(Get-PnpDevice -Class Display)) {
        W ('  ' + $d.InstanceId + ' | ' + $d.Status + ' | problem=' + $d.Problem)
        foreach ($k in @('DEVPKEY_Device_ProblemStatus', 'DEVPKEY_Device_ProblemCode',
                         'DEVPKEY_Device_DriverVersion', 'DEVPKEY_Device_Service')) {
            $p = Get-PnpDeviceProperty -InstanceId $d.InstanceId -KeyName $k
            if ($p -and $null -ne $p.Data) {
                if ($k -match 'Problem') {
                    $u = [uint32](([int64]$p.Data) -band 0xFFFFFFFF)
                    W ('    ' + $k + '=0x{0:X8}' -f $u)
                } else { W ('    ' + $k + '=' + $p.Data) }
            } else { W ('    ' + $k + '=MISSING') }
        }
    }
}

Show 'services' {
    foreach ($s in @('dxgkrnl', 'dxpatch', 'QCDX')) {
        $svc = Get-Service -Name $s
        if ($svc) { W ('  ' + $s + '=' + $svc.Status) } else { W ('  ' + $s + '=MISSING') }
    }
}
W 'DONE'
