#!/usr/bin/env python3
"""Pull BugCheck (event 1001) records out of a Windows System.evtx.

The crash handler writes event 1001 ("The computer has rebooted from a bugcheck")
with BugcheckCode / BugcheckParameter1..4 before the reboot, into a reserved log
block, so it usually survives a hard reset -- it is a second, independent channel
next to the kernel minidump.

usage: evtxbug.py <System.evtx> [--tail N]
"""
import re
import sys

from Evtx.Evtx import Evtx

FIELDS = ("BugcheckCode", "BugcheckParameter1", "BugcheckParameter2",
          "BugcheckParameter3", "BugcheckParameter4")


def main() -> int:
    path = sys.argv[1]
    tail = 5
    for i, a in enumerate(sys.argv):
        if a == "--tail":
            tail = int(sys.argv[i + 1])
    hits = []
    total = 0
    with Evtx(path) as log:
        for rec in log.records():
            total += 1
            try:
                xml = rec.xml()
            except Exception:  # noqa: BLE001
                continue
            if "BugCheck" not in xml and "Bugcheck" not in xml:
                continue
            if "<EventID>1001</EventID>" not in xml and "1001" not in xml[:400]:
                continue
            vals = {}
            for f in FIELDS:
                m = re.search(r'Name="%s">([^<]*)<' % f, xml)
                if m:
                    vals[f] = m.group(1)
            if not vals:
                continue
            hits.append((rec.timestamp() if hasattr(rec, "timestamp") else "?", vals))
    print(f"== {path}: {total} records, {len(hits)} bugcheck event(s)")
    for ts, vals in hits[-tail:]:
        code = vals.get("BugcheckCode", "?")
        try:
            c = int(code, 0)
            code = f"0x{c:08X}"
        except ValueError:
            pass
        ps = " ".join(vals.get(f"BugcheckParameter{i}", "?") for i in range(1, 5))
        print(f"   {ts}  code={code}  params={ps}")
    return 0


if __name__ == "__main__":
    if len(sys.argv) < 2:
        print(__doc__)
        sys.exit(2)
    sys.exit(main())
