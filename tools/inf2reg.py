#!/usr/bin/env python3
"""inf2reg.py - turn the AddReg sections of an INF into `reg add` lines.

Why: this machine hard-resets whenever PnP reconfigures ACPI\\QCOM1A17
(PEP0).  So we cannot let PnP apply [Pep_Device.NT.HW]'s AddReg.  Instead we
reproduce exactly those values on the devnode key ourselves.

usage: inf2reg.py <inf> <sections,csv> <key>
"""
import sys, re

def parse(path, sections):
    raw = open(path,'rb').read()
    for enc in ('utf-16-le','utf-8','latin-1'):
        try:
            t = raw.decode(enc)
            if t.count('[') > 3:
                break
        except Exception:
            continue
    cur = None
    out = []
    for line in t.replace('\r\n','\n').split('\n'):
        s = line.strip()
        if not s or s.startswith(';'):
            continue
        if s.startswith('[') and s.endswith(']'):
            cur = s[1:-1]
            continue
        if cur not in sections:
            continue
        parts = [p.strip() for p in s.split(',')]
        if len(parts) < 4 or parts[0].upper() != 'HKR':
            continue
        sub = parts[1]
        name = parts[2] or None
        typ = parts[3].lower()
        rest = parts[4:]
        if name is None:
            continue
        if 'binary' in typ:
            hexs = ''.join(re.sub(r'^0x','',x).zfill(2) for x in rest)
            out.append((sub, name, 'REG_BINARY', hexs.upper()))
        else:
            val = ','.join(rest).strip('"')
            out.append((sub, name, 'REG_SZ', val))
    return out

def main():
    inf, secs, key = sys.argv[1], sys.argv[2].split(','), sys.argv[3]
    for sub, name, typ, val in parse(inf, set(secs)):
        k = key + (('\\' + sub) if sub else '')
        print('reg add "%s" /v %s /t %s /d "%s" /f' % (k, name, typ, val))

main()
