# devstat.ps1 -- read the GPU devnode's live ProblemStatus (odin m13/m14).
# Writes incrementally to C:\mesa\devstat.txt so a later failure still leaves data.
# NOTE: never write "$var:" in this file -- PowerShell parses that as a drive
# reference and the whole script fails to parse (m13 bug).
$ErrorActionPreference = 'SilentlyContinue'
$log = 'C:\mesa\devstat.txt'
function W($t) { $t | Out-File -FilePath $log -Append -Encoding ascii }

'DEVPROBE ' + (Get-Date -Format 'o') | Out-File -FilePath $log -Encoding ascii

function Dump-Dev($id) {
    W ('--- ' + $id)
    $d = Get-PnpDevice -InstanceId $id
    if ($d) {
        W ('  pnpstatus=' + $d.Status + ' problemcode=' + $d.Problem)
    } else {
        W '  (Get-PnpDevice returned nothing)'
    }
    foreach ($k in @('DEVPKEY_Device_ProblemStatus',
                     'DEVPKEY_Device_ProblemCode',
                     'DEVPKEY_Device_DeviceDesc',
                     'DEVPKEY_Device_DriverInfPath',
                     'DEVPKEY_Device_Service',
                     'DEVPKEY_Device_DriverVersion')) {
        $p = Get-PnpDeviceProperty -InstanceId $id -KeyName $k
        if ($p -and $null -ne $p.Data) {
            if ($k -eq 'DEVPKEY_Device_ProblemStatus' -or $k -eq 'DEVPKEY_Device_ProblemCode') {
                $u = [uint32](([int64]$p.Data) -band 0xFFFFFFFF)
                W ('  ' + $k + '=0x{0:X8}' -f $u)
            } else {
                W ('  ' + $k + '=' + $p.Data)
            }
        } else {
            W ('  ' + $k + '=MISSING')
        }
    }
}

W '=== display class ==='
$any = $false
foreach ($d in @(Get-PnpDevice -Class Display)) {
    $any = $true
    Dump-Dev $d.InstanceId
}
if (-not $any) { W '(no Display class devices at all)' }

W '=== explicit ACPI instances ==='
foreach ($id in @('ACPI\VEN_QCOM&DEV_1A36&SUBSYS_AND08350&REV_000F\0',
                  'ACPI\VEN_QCOM&DEV_1A36&SUBSYS_AND08350&REV_000F\1')) {
    Dump-Dev $id
}

W '=== services ==='
foreach ($s in @('dxgkrnl', 'dxpatch', 'QCDX')) {
    $svc = Get-Service -Name $s
    if ($svc) { W ('  ' + $s + ' service=' + $svc.Status) }
    else { W ('  ' + $s + ' service=MISSING') }
}

W '=== C:\dxpatch.log ==='
if (Test-Path 'C:\dxpatch.log') {
    foreach ($l in Get-Content 'C:\dxpatch.log') { W ('  ' + $l) }
} else {
    W 'MISSING C:\dxpatch.log (driver never ran?)'
}
W 'DONE'
