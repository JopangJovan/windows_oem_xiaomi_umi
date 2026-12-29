#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Packs the infrared remotes of Flipper-IRDB (https://github.com/Lucaslhm/Flipper-IRDB) into remotes.dat for Remote.exe.
usage: python3 -I pack.py FLIPPER-IRDB-FOLDER remotes.dat [--skip LIST]
LIST: text file with paths to leave out, one per line. Only files added after commit 2319685 are under CC0."""
import gzip, os, re, sys

NAMES = {
    'ACs': 'Air conditioners', 'Audio_and_Video_Receivers': 'Receivers and amplifiers', 'Blu-Ray': 'Blu-ray players',
    'Bidet': 'Bidets', 'Cable_Boxes': 'TV boxes: cable and satellite', 'CCTV': 'Security cameras', 'Car_Multimedia': 'Car multimedia',
    'CD_Players': 'CD players', 'Converters': 'Switches and converters', 'KVM': 'Switches and converters', 'KVMs': 'Switches and converters',
    'Digital_Signs': 'Digital signs', 'Dust_Collectors': 'Dust collectors', 'DVB-T': 'TV boxes: antenna (DVB-T)', 'DVD_Players': 'DVD players',
    'Head_Units': 'Car multimedia', 'Laserdisc': 'LaserDisc', 'LED_Lighting': 'Lights and LED strips', 'Miscellaneous': 'Other devices',
    'SoundBars': 'Soundbars', 'Streaming_Devices': 'TV boxes: streaming', 'SuperSonic': 'TVs', 'TVs': 'TVs', 'TV_Tuner': 'TV tuners',
    'Touchscreen_Displays': 'Touchscreen displays', 'Universal_TV_Remotes': 'Universal remotes', 'VCR': 'Video recorders',
}
FIRST = ['TVs', 'TV boxes: streaming', 'TV boxes: cable and satellite', 'TV boxes: antenna (DVB-T)', 'Air conditioners', 'Fans',
         'Lights and LED strips', 'Projectors', 'Soundbars', 'Receivers and amplifiers']
# A lift that carries a person must not start because somebody tries codes.
LEFT_OUT = {'_Converted_', 'Handicap_Ceiling_Lifts'}
PROTOCOLS = {'NEC', 'NECext', 'NEC42', 'NEC42ext', 'Samsung32', 'RC5', 'RC5X', 'RC6', 'SIRC', 'SIRC15', 'SIRC20', 'Kaseikyo', 'RCA', 'Pioneer'}

def plain(s):
    return re.sub(r'\s+', ' ', s.replace('_', ' ')).strip()

def number(s): # four bytes, lowest first
    return int.from_bytes(bytes.fromhex(s), 'little')

def buttons(path):
    out, cur = [], {}
    def end():
        if not cur.get('name'):
            return
        name = plain(cur['name']) or '?'
        if cur.get('type') == 'parsed' and cur.get('protocol') in PROTOCOLS:
            code = '%s %X %X' % (cur['protocol'], number(cur['address']), number(cur['command']))
        elif cur.get('type') == 'raw':
            t = [int(x) for x in cur['data'].split()]
            hz = int(cur['frequency'])
            if len(t) % 2 == 0:
                t.pop() # a pause at the end says nothing
            if not t or min(t) <= 0 or max(t) > 450000 or sum(t) > 10000000 or not 20000 <= hz <= 58000:
                raise ValueError('raw signal out of range')
            code = '%d %s' % (hz, ' '.join(map(str, t)))
        else:
            raise ValueError('unknown type ' + str(cur.get('type')) + ' ' + str(cur.get('protocol')))
        out.append((name, code))
    with open(path, encoding='utf-8-sig', errors='replace') as f:
        for line in f:
            key, colon, value = line.partition(':')
            key, value = key.strip().lower(), value.strip()
            if line.startswith('#') or not colon:
                continue
            if key == 'name':
                try: end()
                except (KeyError, ValueError) as e: bad.append((path, cur.get('name'), repr(e)))
                cur = {}
            cur[key] = value
    try: end()
    except (KeyError, ValueError) as e: bad.append((path, cur.get('name'), repr(e)))
    return out

root, target = sys.argv[1:3]
skip = set(open(sys.argv[4], encoding='utf-8').read().split('\n')) if len(sys.argv) > 4 and sys.argv[3] == '--skip' else set()
bad, tree, skipped = [], {}, 0
for folder, _, files in os.walk(root):
    for f in files:
        path = os.path.join(folder, f)
        rel = os.path.relpath(path, root).replace(os.sep, '/')
        part = rel.split('/')
        if not f.endswith('.ir') or part[0] in LEFT_OUT:
            continue
        if rel in skip:
            skipped += 1
            continue
        keys = buttons(path)
        if not keys:
            continue
        brand = plain(part[1]) if len(part) > 2 else 'No brand'
        model = ' / '.join(plain(p) for p in part[2:-1] + [part[-1][:-3]])
        if model.lower().startswith(brand.lower() + ' '):
            model = model[len(brand) + 1:]
        group = tree.setdefault(NAMES.get(part[0], plain(part[0]).capitalize() if part[0] != 'MiniDisc' else 'MiniDisc'), {}).setdefault(brand, {})
        while model in group:
            model += ' (2)'
        group[model] = keys

lines, count, total = [], 0, 0
for c in sorted(tree, key=lambda c: (FIRST.index(c) if c in FIRST else len(FIRST), c == 'Other devices', c.lower())):
    lines.append('C' + c)
    for b in sorted(tree[c], key=lambda b: (b == 'No brand', b.lower())):
        lines.append('B' + b)
        for m in sorted(tree[c][b], key=str.lower):
            lines.append('M' + m)
            count += 1
            for name, code in tree[c][b][m]:
                lines.append('K' + name.replace('\t', ' ') + '\t' + code)
                total += 1
with open(target, 'wb') as f, gzip.GzipFile('', 'wb', 9, f, 0) as z:
    z.write('\n'.join(lines).encode())
print('%d remotes, %d buttons, %d kinds, %d bytes; %d files skipped, %d buttons unusable' % (count, total, len(tree), os.path.getsize(target), skipped, len(bad)))
for b in bad[:12]:
    print('  ', *b)
