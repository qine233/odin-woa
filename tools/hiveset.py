#!/usr/bin/env python3
"""Minimal offline-registry editor on top of hivexsh.

hivexsh's `setval N` replaces *every* value at a node, so this wrapper always
reads the existing values first, applies the requested overrides, and re-emits
the whole set. That was the bug that silently wiped BlTest early on.

Usage:
  hiveset.py <hive> \
      --set-str  'ControlSet001\\Services\\QCDX' ImagePath '\SystemRoot\...' \
      --set-exp  'path' Name 'value' \
      --set-dword 'path' Name 0x10 \
      --delete   'path' Name

Values are written with correct types:
  REG_SZ -> string:"..."      REG_EXPAND_SZ -> expandstring:"..."
  REG_DWORD -> dword:0x........
"""
import subprocess, sys, argparse, re

def lsval(hive, key):
    p = subprocess.run(['hivexsh', hive],
                       input='cd \\%s\nlsval\nquit\n' % key,
                       capture_output=True, text=True)
    out = []
    for line in p.stdout.replace('\r', '').splitlines():
        if '=' in line and line.startswith('"'):
            name = line[1:line.index('"', 1)]
            val = line[line.index('=') + 1:]
            out.append((name, val))
    return out

def to_hivexsh(val):
    """Convert an lsval rendering back into a hivexsh input value."""
    if val.startswith('dword:'):
        return 'dword:0x%08x' % int(val[6:], 16)
    m = re.match(r'^(str|string)\((\d+)\):"(.*)"$', val)
    if m:
        t = int(m.group(2))
        body = m.group(3)
        if t == 2:      # REG_EXPAND_SZ
            return 'expandstring:"%s"' % body
        return 'string:"%s"' % body
    m = re.match(r'^str\((\d+)\):"(.*)"$', val)
    if m:
        return 'expandstring:"%s"' % m.group(2) if int(m.group(1)) == 2 else 'string:"%s"' % m.group(2)
    m = re.match(r'^"?(.*?)"?$', val)
    # fall back: treat as plain string
    if val.startswith('hex(') or val.startswith('hex:'):
        return val          # hex(N):.. passes straight through
    return 'string:"%s"' % val.strip('"')

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('hive')
    ap.add_argument('--set-str', nargs=3, action='append', default=[], metavar=('KEY', 'NAME', 'VALUE'))
    ap.add_argument('--set-exp', nargs=3, action='append', default=[], metavar=('KEY', 'NAME', 'VALUE'))
    ap.add_argument('--set-dword', nargs=3, action='append', default=[], metavar=('KEY', 'NAME', 'VALUE'))
    ap.add_argument('--delete', dest='delete', nargs=2, action='append', default=[], metavar=('KEY', 'NAME'))
    ap.add_argument('--write', action='store_true', help='actually commit (otherwise dry-run)')
    a = ap.parse_args()

    ops = {}   # key -> {name: new hivexsh value | None}
    for kind, group in (('str', a.set_str), ('exp', a.set_exp), ('dword', a.set_dword)):
        for key, name, value in group:
            if kind == 'str':
                v = 'string:"%s"' % value
            elif kind == 'exp':
                v = 'expandstring:"%s"' % value
            else:
                v = 'dword:0x%08x' % int(value, 0)
            ops.setdefault(key, {})[name] = v
    for key, name in a.delete:
        ops.setdefault(key, {})[name] = None

    for key, changes in ops.items():
        cur = dict(lsval(a.hive, key))
        merged = {}
        for name, val in cur.items():
            if name in changes:
                continue
            merged[name] = to_hivexsh(val)
        for name, val in changes.items():
            if val is not None:
                merged[name] = val
        lines = ['cd \\%s' % key, 'setval %d' % len(merged)]
        for name, val in merged.items():
            lines += [name, val]
        lines += ['commit', 'quit']
        print('== %s : %d values (%d changed)' % (key, len(merged), len([c for c in changes.values()])))
        for name, val in merged.items():
            mark = ' *' if name in changes else '  '
            print('  %s%s = %s' % (mark, name, val[:120]))
        if a.write:
            p = subprocess.run(['hivexsh', '-w', a.hive], input='\n'.join(lines) + '\n',
                               capture_output=True, text=True)
            if p.returncode != 0:
                print(p.stdout, p.stderr, file=sys.stderr)
                sys.exit(1)

if __name__ == '__main__':
    main()
