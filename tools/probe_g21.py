#!/usr/bin/env python3
"""insert the g21 GPU forced-start block into out/probe.ps1 (keeps CRLF)."""
p = 'out/probe.ps1'
s = open(p, 'rb').read().decode('utf-8')
if 'GPU FORCE START' in s:
    print('already present')
    raise SystemExit
marker = 'Start-Sleep -Seconds 25\r\n'
assert marker in s, 'marker missing'
block = r'''
# ------------------------------------------ GPU forced start (g21)
# A failed device is not retried reliably at boot, so force one fresh attempt and
# read the problem status right after it.  The patched qcdxkm kMD answers with a
# distinct negative code per AddDevice sub-step (0xFFFExxxx / 0xFFF7-FFF0).
Sec "GPU FORCE START"
$dev = 'ACPI\VEN_QCOM&DEV_1A36&SUBSYS_AND08350&REV_000F\0'
$dg = 'C:\Windows\System32\drivers\qcdxkm8350.diag.sys'
if (Test-Path $dg) {
    W ("   diag.sys " + (Get-Item $dg).Length + " B  sha256=" + (Get-FileHash $dg -Algorithm SHA256).Hash)
} else { W "   diag.sys MISSING" }
function GpuStat($tag) {
    $d = Get-PnpDevice -InstanceId $dev
    $ps = $null
    try { $ps = (Get-PnpDeviceProperty -InstanceId $dev -KeyName 'DEVPKEY_Device_ProblemStatus' -ErrorAction Stop).Data } catch { }
    $hx = 'n/a'
    if ($null -ne $ps) { $hx = ('0x{0:X8}' -f [uint32]$ps) }
    W ("   [" + $tag + "] status=" + $d.Status + " problem=" + $d.Problem + " problemstatus=" + $hx)
}
GpuStat 'before'
$t0 = Get-Date
cmd /c "pnputil /restart-device `"$dev`" > C:\Users\Public\woa-diag\pnputil.txt 2>&1"
W ("   pnputil rc=" + $LASTEXITCODE + "  elapsed=" + [int]((Get-Date) - $t0).TotalSeconds + "s")
Start-Sleep -Seconds 4
GpuStat 'after'
if (Test-Path 'C:\Users\Public\woa-diag\pnputil.txt') {
    Get-Content 'C:\Users\Public\woa-diag\pnputil.txt' | ForEach-Object { W ("   | " + $_) }
}
W "-- pnp events since restart"
Dump (Get-WinEvent -FilterHashtable @{LogName='System'; StartTime=$t0} -ErrorAction SilentlyContinue |
      Where-Object { $_.ProviderName -match 'Kernel-PnP|Kernel-WDF' } |
      Select-Object TimeCreated, Id, ProviderName, @{n='M';e={ ($_.Message -replace "`r?`n", ' ') }} |
      Format-Table -AutoSize -Wrap)
'''.replace('\n', '\r\n')
s = s.replace(marker, marker + block, 1)
open(p, 'wb').write(s.encode('utf-8'))
print('inserted %d bytes' % len(block))
