#!/usr/bin/env python3
"""Scan an ETL (or any binary) for the KMD's trace tags and interesting ASCII."""
import re, sys, os

KEYS = ['adddevice', 'startdevice', 'blackscreen', 'qcdxkmd', 'panel', 'qcdx',
        'adreno', 'dxgkrnl', 'Dxgk', 'fail', 'Fail', 'cm_prob', 'problem',
        'resource', 'SMMU', 'smmu', 'display', 'Display', 'Firmware',
        'FirmwareEnvironment', 'UEFIDisplayInfo', 'edid', 'Edid', 'panelcfg',
        'Panel', 'brightness', 'luminance', 'power', 'Power', 'Parse', 'parse']

def runs(data, enc, minlen=6):
    if enc == 'a':
        pat = re.compile(rb'[ -~]{%d,}' % minlen)
        for m in pat.finditer(data):
            yield m.start(), m.group().decode('ascii', 'replace')
    else:
        pat = re.compile((r'(?:[ -~]\x00){%d,}' % minlen).encode())
        for m in pat.finditer(data):
            yield m.start(), m.group().decode('utf-16-le', 'replace')

def main(path):
    data = open(path, 'rb').read()
    print(f'== {path}  {len(data)} bytes')
    if data[:4] == b'ElfF':
        print('   (ETL magic "ElfF" ok)')
    seen = set()
    for enc in ('a', 'u'):
        hits = []
        for off, s in runs(data, enc):
            low = s.lower()
            if any(k.lower() in low for k in KEYS):
                if s not in seen:
                    seen.add(s)
                    hits.append((off, s))
        print(f'-- {enc} hits: {len(hits)}')
        for off, s in hits[:120]:
            print(f'   {off:#08x} {s[:160]}')

if __name__ == '__main__':
    for p in sys.argv[1:]:
        if os.path.exists(p):
            main(p)
        else:
            print('missing', p)
