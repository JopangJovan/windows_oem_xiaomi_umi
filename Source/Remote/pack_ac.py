#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Packs the air conditioner tables of SmartIR (https://github.com/smartHomeHub/SmartIR, MIT license) into ac.dat for
Remote.exe.   usage: python3 -I pack_ac.py SMARTIR-FOLDER ac.dat
ac.dat is a ZIP file: "index" with one line for each air conditioner, and one file for each with its signals and table."""
import base64, collections, glob, json, os, re, struct, sys, zipfile

def times(text, encoding, controller):
    """light, pause, light ... in microseconds"""
    if not text or text == '[]':
        return None
    if isinstance(text, list) and isinstance(text[0], str): # several signals one after the other
        t = []
        for x in text:
            t += ([30000] if t else []) + (times(x, encoding, controller) or [])
        return t
    if encoding == 'Base64': # Broadlink: 0x26, repeats, length, then units of 8192/269 us; 0 = two bytes follow
        b = base64.b64decode(text + '=' * (-len(text) % 4))
        if b[0] != 0x26:
            raise ValueError('not infrared')
        end = min(len(b), 4 + struct.unpack('<H', b[2:4])[0])
        t, i = [], 4
        while i < end:
            v = b[i]
            i += 1
            if v == 0:
                if i + 2 > end:
                    break
                v = b[i] << 8 | b[i + 1]
                i += 2
            t.append(round(v * 8192 / 269))
        t = t * (b[1] + 1) if len(t) % 2 == 0 else t
    elif isinstance(text, list) or re.match(r'^[\[\s\-0-9]', text) and re.fullmatch(r'[\[\]\s,\-0-9.]+', text):
        t = [abs(int(float(x))) for x in (text if isinstance(text, list) else re.findall(r'-?\d+(?:\.\d+)?', text))]
    else: # Xiaomi: 0xA567, edges, 16 times, then pairs of indexes
        b = base64.b64decode(text + '=' * (-len(text) % 4))
        if b[:2] != b'\x67\xa5':
            raise ValueError('unknown format')
        table, t = struct.unpack('<16I', b[4:68]), []
        for x in b[68:68 + (struct.unpack('<H', b[2:4])[0] + 1) // 2]:
            t += [table[x & 15], table[x >> 4]]
    while t and (len(t) % 2 == 0 or t[-1] == 0):
        t.pop()
    if len(t) < 20 or min(t) <= 0 or max(t) > 450000 or sum(t) > 3000000:
        raise ValueError('no usable signal')
    return t

def classes(values):
    """recorded times spread a little around the real ones: groups them, returns time -> common time"""
    out, group = {}, []
    count = collections.Counter(values)
    def close():
        middle = sorted(v for v in group for _ in range(count[v]))
        out.update((v, middle[len(middle) // 2]) for v in group)
    for v in sorted(count):
        if group and (v - group[-1] > max(45, group[-1] * 0.06) or v - group[0] > max(260, group[0] * 0.3)):
            close()
            group = []
        group.append(v)
    close()
    return out

LETTERS = ''.join(chr(c) for c in range(33, 127))
MODES = {'cool': 'Cool', 'heat': 'Heat', 'dry': 'Dry', 'fan_only': 'Fan', 'heat_cool': 'Auto', 'auto': 'Auto'}

both = False
def nice(s):
    s = re.sub(r'(?<=[a-z])(?=[A-Z0-9])', ' ', str(s)).replace('_', ' ').strip()
    if s.lower() in ('mid', 'med', 'middle') and not both: # some have "mid" and "medium"
        return 'Medium'
    return s[:1].upper() + s[1:].lower()

def number(s):
    try:
        return float(s)
    except ValueError:
        return None

index, files, seen, problems, signals = [], {}, set(), collections.Counter(), 0
for path in sorted(glob.glob(os.path.join(sys.argv[1], 'codes/climate/*.json'))):
    name = os.path.basename(path)[:-5]
    j = json.load(open(path, encoding='utf-8-sig'))
    rows, single = {}, {} # (mode, fan, swing) -> temperature -> signal
    def leaf(v):
        try:
            return times(v, j['commandsEncoding'], j['supportedController'])
        except (ValueError, IndexError, struct.error) as e:
            problems[name + ' ' + str(e)[:40]] += 1
    fans = [str(f) for f in j['fanModes'] if number(f) is not None and number(f) < 10]
    for mode, sub in j['commands'].items():
        if not isinstance(sub, dict):
            if mode in ('on', 'off'):
                single[mode] = leaf(sub)
            continue
        def walk(node, fan, swing, temp):
            if isinstance(node, dict):
                for k, v in node.items():
                    if number(k) is not None and not isinstance(v, dict) and not (fan is None and k in fans):
                        walk(v, fan, swing, number(k))
                    elif fan is None:
                        walk(v, k, swing, temp)
                    else:
                        walk(v, fan, k, temp)
            else:
                t = leaf(node)
                if t:
                    rows.setdefault((mode, fan or '', swing or ''), {})[temp] = t
        walk(sub, None, None, None)
    both = any(str(x).lower() == 'medium' for r in rows for x in r[1:]) and any(str(x).lower() in ('mid', 'med', 'middle') for r in rows for x in r[1:])
    everything = [t for r in rows.values() for t in r.values()] + [t for t in single.values() if t]
    if not rows or not single.get('off'):
        problems[name + ' left out: no table or no off'] += 1
        continue
    light, dark = classes([x for t in everything for x in t[::2]]), classes([x for t in everything for x in t[1::2]])
    known = sorted(set(light.values()) | set(dark.values()))
    if len(known) > len(LETTERS): # very noisy recording: a fixed grid
        grid = lambda x: max(30, int(round(x / 60.0)) * 60) if x < 5000 else int(round(x / 1500.0)) * 1500
        light = {x: grid(x) for x in light}
        dark = {x: grid(x) for x in dark}
        known = sorted(set(light.values()) | set(dark.values()))
    if len(known) > len(LETTERS):
        problems[name + ' left out: too noisy'] += 1
        continue
    letter = dict(zip(known, LETTERS))
    order = {}
    def ref(t):
        s = ''.join(letter[(dark if i % 2 else light)[x]] for i, x in enumerate(t))
        return order.setdefault(s, len(order))
    out = ['T' + ' '.join(map(str, known))]
    for k in ('off', 'on'):
        if single.get(k):
            out.append('%s\t%d' % (k, ref(single[k])))
    for (mode, fan, swing), r in rows.items():
        label = 'Heat/Cool' if mode == 'heat_cool' and 'auto' in j['commands'] else MODES.get(mode, nice(mode))
        out.append('R\t%s\t%s\t%s\t%s' % (label, nice(fan), nice(swing), ' '.join(
            '%s:%d' % ('*' if temp is None else '%g' % temp, ref(t)) for temp, t in sorted(r.items(), key=lambda x: x[0] or 0))))
    body = '\n'.join(out + ['S' + s for s in order]) + '\n'
    brand = j['manufacturer'].strip()
    if (brand.lower(), body) in seen:
        continue
    seen.add((brand.lower(), body))
    models = [re.sub(r'\s+', ' ', str(m)).strip() for m in j['supportedModels']]
    # the signal to look for the right table with: cooling at 24 degrees, or the nearest to it
    pick = min(((mode not in ('cool', 'auto', 'heat_cool'), mode != 'cool', abs((temp or 24) - 24), fan != 'auto'), t)
               for (mode, fan, swing), r in rows.items() for temp, t in r.items())
    shown = MODES.get(next(m for (m, f, s), r in rows.items() if any(t is pick[1] for t in r.values())), 'On')
    index.append('\t'.join([name, brand, ', '.join(models) or 'Unknown model', shown,
                            '38000 ' + ' '.join(str((dark if i % 2 else light)[x]) for i, x in enumerate(pick[1]))]))
    files[name] = body
    signals += len(order)
index.sort(key=lambda l: (l.split('\t')[1].lower(), l.split('\t')[2].lower()))
with zipfile.ZipFile(sys.argv[2], 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for name, text in [('index', '\n'.join(index) + '\n')] + sorted(files.items()):
        z.writestr(zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0)), text.encode(), zipfile.ZIP_DEFLATED, 9)
print('%d air conditioners, %d brands, %d signals, %d bytes' % (len(files), len({l.split('\t')[1].lower() for l in index}), signals, os.path.getsize(sys.argv[2])))
total = collections.Counter()
for k, v in problems.items():
    total[k.split(' ', 1)[1]] += v
print(total.most_common())
print([k for k in problems if 'left out' in k])
