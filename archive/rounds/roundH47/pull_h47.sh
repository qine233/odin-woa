#!/bin/zsh
# Round H47 pull: h47 diag results + live kernel peplog + forensic (read-only NTFS/ESP mounts; no writes)
setopt NULL_GLOB
set -o pipefail
cd ${HOME}/.gemini/antigravity/scratch/woa-odin
D=ODIN_SERIAL_PLACEHOLDER
O=out/umdtest/roundH47/out
adb -s $D shell 'mkdir -p /mnt/win /mnt/esp; LC_ALL=C tr -d "\r" < /proc/mounts | grep -q " /mnt/win " || mount.ntfs -o ro /dev/block/by-name/win /mnt/win; LC_ALL=C tr -d "\r" < /proc/mounts | grep -q " /mnt/esp " || mount -o ro /dev/block/by-name/esp /mnt/esp; echo MOUNTED'
rm -rf $O
mkdir -p $O/h47 $O/journal $O/forensic
adb -s $D shell 'ls -la --full-time /mnt/win/woa-diag/peplog_h47.txt 2>&1' | LC_ALL=C tr -d '\r' | tee $O/forensic/peplog_live_ls.txt
adb -s $D pull /mnt/win/woa-diag/peplog_h47.txt $O/h47/peplog_h47.txt 2>&1 | tail -2 || true
adb -s $D pull /mnt/win/Windows/System32/LogFiles/peplog_h47.txt $O/h47/peplog_logfiles.txt 2>&1 | tail -2 || true
adb -s $D pull /mnt/win/woa-diag/h47/. $O/h47/ 2>&1 | tail -3 || true
adb -s $D pull /mnt/win/Windows/System32/LogFiles/Q2qGpu/. $O/journal/ 2>&1 | tail -2 || true
echo '--- mtimes h47/journal/topaz'
adb -s $D shell 'ls -la --full-time /mnt/win/woa-diag/h47 /mnt/win/Windows/System32/LogFiles/Q2qGpu /mnt/win/ProgramData/topaz 2>/dev/null' | LC_ALL=C tr -d '\r'
adb -s $D shell 'ls -la --full-time /mnt/win/Windows/Minidump /mnt/win/Windows/LiveKernelReports /mnt/win/Windows/MEMORY.DMP /mnt/win/Windows/System32/winevt/Logs/System.evtx /mnt/win/Windows/System32/config/SYSTEM /mnt/win/Windows/System32/config/SYSTEM.LOG1 /mnt/win/Windows/System32/config/SYSTEM.LOG2 2>&1' | LC_ALL=C tr -d '\r' | tee $O/forensic/listing.txt
adb -s $D pull /mnt/win/Windows/Minidump/. $O/forensic/Minidump/ 2>&1 | tail -2 || true
adb -s $D pull /mnt/win/Windows/LiveKernelReports/. $O/forensic/LiveKernelReports/ 2>&1 | tail -2 || true
adb -s $D pull /mnt/win/Windows/System32/winevt/Logs/System.evtx $O/forensic/ 2>&1 | tail -1 || true
adb -s $D pull /mnt/win/Windows/System32/config/SYSTEM $O/forensic/SYSTEM.pull 2>&1 | tail -1 || true
if adb -s $D shell 'test -f /mnt/win/Windows/MEMORY.DMP' >/dev/null 2>&1; then
  echo "WARNING: MEMORY.DMP exists; pulling to $O/forensic/MEMORY.DMP"
  adb -s $D pull /mnt/win/Windows/MEMORY.DMP $O/forensic/MEMORY.DMP 2>&1 | tail -1 || true
fi
adb -s $D shell 'md5sum /mnt/win/Windows/System32/q2qa660umd.dll /mnt/win/Windows/System32/drivers/Q2qA660Pnp.sys /mnt/win/woa-diag/d11/d3d11probe.exe /mnt/win/Windows/System32/drivers/odinpep66.sys /mnt/win/woa-diag/kmd_prev/odinpep66.v17a.sys.bak /mnt/win/Windows/System32/drivers/fxppm.sys /mnt/win/Windows/System32/drivers/qcvss8350.mbn /mnt/win/ProgramData/topaz/umd.log.enable /mnt/esp/OdinQueue/000-h47.cmd' | LC_ALL=C tr -d '\r' | tee $O/forensic/md5.txt

echo '=== h47 status'; cat $O/h47/status.txt 2>/dev/null | LC_ALL=C tr -d '\r' || echo missing
echo '=== live peplog head'; head -40 $O/h47/peplog_h47.txt 2>/dev/null | LC_ALL=C tr -d '\r' || echo missing
echo '=== live peplog tail'; tail -60 $O/h47/peplog_h47.txt 2>/dev/null | LC_ALL=C tr -d '\r' || true
echo '=== live peplog key lines'
grep -nE 'LIVE|HB|EVT|PEPREG|PEP_PREP|PEP_REGDEV|PEP_CAPS|PEP_QFB|PEP_PCAPS|PEP_CONSTR|PEP_DISC|PEP_DOMINFO|PEP_SET|PEP_IDLE|PEP_UNH|PEP_DEVN|PEP_PWRST|PEP_UNREG|DRV_|LIVE_THR|DriverEntry|EPSS_|ADDDEV|FDO_START' $O/h47/peplog_h47.txt 2>/dev/null | LC_ALL=C tr -d '\r' | head -260 || true
echo '=== pwrdiag'; cat $O/h47/pwrdiag.txt 2>/dev/null | LC_ALL=C tr -d '\r' | head -130 || true
echo '=== h47 peplog key lines'
grep -nE 'HI-IRQL|PEPREG|PEP_PREP|PEP_REGDEV|PEP_CAPS|PEP_QFB|PEP_PCAPS|PEP_CONSTR|PEP_DISC|PEP_DOMINFO|PEP_SET|PEP_LPI|PEP_IDLE|PEP_UNH|PEP_DEVN|PEP_PWRST|PEP_FB|PEPCALL|PEPSTATE|PEP_OPPS|PEP_OPP_DONE|PEPDIAG|PEP_PLUGIN|QCPEP|EPSS_|FDO_START|DriverEntry' $O/h47/peplog.txt 2>/dev/null | LC_ALL=C tr -d '\r' | head -260 || true
echo '=== h47 peplog tail'; tail -30 $O/h47/peplog.txt 2>/dev/null | LC_ALL=C tr -d '\r' || true
echo '=== regq2q'; cat $O/h47/regq2q.txt 2>/dev/null | LC_ALL=C tr -d '\r' | head -30 || true
echo '=== regproc'; cat $O/h47/regproc.txt 2>/dev/null | LC_ALL=C tr -d '\r' | head -20 || true
echo '=== journal files'
ls -la $O/journal 2>/dev/null
for f in $O/journal/*.jsonl; do
  [ -f "$f" ] || continue
  echo "## $(basename $f) lines=$(wc -l < "$f") md5=$(md5 -q "$f")"
  grep -inE 'resync|crash|reset|0x133|bugcheck|pep|lmh|venus|pil_' "$f" 2>/dev/null | tail -80 | LC_ALL=C tr -d '\r' || true
done
echo '=== forensic pulled'
find $O/forensic -maxdepth 2 -type f -exec ls -l {} \; 2>/dev/null || true
if [ -f $O/forensic/SYSTEM.pull ]; then
  echo "SYSTEM.pull md5=$(md5 -q $O/forensic/SYSTEM.pull) size=$(stat -f%z $O/forensic/SYSTEM.pull)"
  python3 - <<'PY'
import struct
p='out/umdtest/roundH47/out/forensic/SYSTEM.pull'
d=open(p,'rb').read()
print('SYSTEM header seq1=0x%x seq2=0x%x clean=%s md5(open)' % (struct.unpack_from('<I',d,4)[0],struct.unpack_from('<I',d,8)[0],struct.unpack_from('<I',d,4)[0]==struct.unpack_from('<I',d,8)[0]))
PY
  /opt/homebrew/bin/hivexget $O/forensic/SYSTEM.pull 'ControlSet001\Services\Q2qA660Pnp\Parameters' 2>/dev/null | LC_ALL=C tr -d '\r' | grep -E 'EarlyAttempts|RebootAtSec' || true
  /opt/homebrew/bin/hivexget $O/forensic/SYSTEM.pull 'ControlSet001\Services\odinpep' 2>/dev/null | LC_ALL=C tr -d '\r' | head -10 || true
fi
