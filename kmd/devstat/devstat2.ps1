# devstat2.ps1 -- m22: full environment snapshot for the Adreno devnode.
# Goal: find out WHY qcdx's start path returns STATUS_NO_MEMORY.
# Writes incrementally to C:\mesa\devstat.txt so a later failure still leaves data.
# NOTE: never write "$var:" in this file (PowerShell parses it as a drive reference).
$ErrorActionPreference = 'SilentlyContinue'
$log = 'C:\mesa\devstat.txt'
function W($t) { $t | Out-File -FilePath $log -Append -Encoding ascii }
function Try($label, $sb) { W ('--- ' + $label); try { & $sb } catch { W ('  EXC ' + $_.Exception.Message) } }
$gpuId = 'ACPI\VEN_QCOM&DEV_1A36&SUBSYS_AND08350&REV_000F\0'

'DEVPROBE2 ' + (Get-Date -Format 'o') | Out-File -FilePath $log -Encoding ascii

W '=== memory ==='
$cs = Get-CimInstance Win32_ComputerSystem
$os = Get-CimInstance Win32_OperatingSystem
if ($cs) { W ('  TotalPhysicalMemory=' + $cs.TotalPhysicalMemory + ' (' + [math]::Round($cs.TotalPhysicalMemory/1GB,2) + ' GiB)') }
if ($os) {
    W ('  TotalVisibleMemoryKB=' + $os.TotalVisibleMemorySize + ' FreePhysicalKB=' + $os.FreePhysicalMemory)
}
$pa = Get-CimInstance Win32_PhysicalMemoryArray
if ($pa) { foreach ($m in $pa) { W ('  PhysMemArray MaxCapacityKB=' + $m.MaxCapacityEx + ' devices=' + $m.MemoryDevices) } }

W '=== video controllers ==='
foreach ($v in @(Get-CimInstance Win32_VideoController)) {
    W ('  ' + $v.Name + ' | status=' + $v.Status + ' | cfgErr=' + $v.ConfigManagerErrorCode +
       ' | drv=' + $v.DriverVersion + ' | ram=' + $v.AdapterRAM + ' | id=' + $v.PNPDeviceID)
}

W '=== PnP entity (GPU) ==='
$g = Get-CimInstance Win32_PnPEntity | Where-Object { $_.PNPDeviceID -like 'ACPI\VEN_QCOM&DEV_1A36*' }
foreach ($e in @($g)) {
    W ('  ' + $e.PNPDeviceID + ' | cfgErr=' + $e.ConfigManagerErrorCode + ' | status=' + $e.Status +
       ' | svc=' + $e.Service + ' | ' + $e.Description)
}

W '=== assigned resources (GPU) ==='
$res = Get-CimInstance Win32_PnPAllocatedResource | Where-Object { "$($_.Dependent)" -match 'VEN_QCOM&DEV_1A36' }
$n = 0
foreach ($r in @($res)) {
    $n++
    W ('  ant=' + $r.Antecedent + ' dep=' + $r.Dependent)
}
if ($n -eq 0) { W '  (no allocated resources reported for the GPU node)' }

W '=== pnputil resources (GPU) ==='
Try 'pnputil GPU' { pnputil /enum-devices /resources /instanceid $gpuId 2>&1 | ForEach-Object { W ('  ' + $_) } }

W '=== Display class devnodes ==='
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

W '=== DxgKrnl-Admin last events (rendered) ==='
Try 'dxg events' {
    Get-WinEvent -LogName 'Microsoft-Windows-DxgKrnl-Admin' -MaxEvents 5 |
        ForEach-Object { W ('  [' + $_.TimeCreated.ToString('HH:mm:ss') + '] id=' + $_.Id + ' :: ' + ($_.Message -replace "`r?`n", ' ')) }
}

W '=== services ==='
foreach ($s in @('dxgkrnl', 'dxpatch', 'QCDX')) {
    $svc = Get-Service -Name $s
    if ($svc) { W ('  ' + $s + '=' + $svc.Status) } else { W ('  ' + $s + '=MISSING') }
}
W 'DONE'
