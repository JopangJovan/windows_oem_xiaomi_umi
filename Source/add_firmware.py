#!/usr/bin/env python3
"""add_firmware.py INF FOLDER TARGET - puts all files of FOLDER into the driver package of INF, the same way as Qualcomm's own packages do it.
The files are copied next to the INF (folder fw) and Windows copies them to TARGET (below System32\\drivers) when the driver is installed.
Subfolders are kept. A package needs every file name only once, so files with the same name get a number; equal files are stored once.
The INF needs the markers ';@CopyFiles', ';@DestinationDirs' and ';@SourceDisksFiles'. Prints the package files for the catalog.
"""

import sys, os, re, hashlib, shutil

inf, src, target = sys.argv[1:4]
src = src.rstrip('/')
out = os.path.join(os.path.dirname(os.path.abspath(inf)), 'fw')
os.makedirs(out, exist_ok=True)
stored, names, dirs = {}, set(), {}
for root, _, files in sorted(os.walk(src)):
    for f in sorted(files):
        p = os.path.join(root, f)
        if f.startswith('.') or not os.path.getsize(p):
            continue  # Windows refuses packages with empty files
        h = hashlib.sha256(open(p, 'rb').read()).hexdigest()
        if h not in stored:
            n, i, (a, b) = f, 0, os.path.splitext(f)
            while n.lower() in names:
                i += 1
                n = f'{a}_{i:03d}{b}'
            names.add(n.lower())
            stored[h] = n
            shutil.copyfile(p, os.path.join(out, n))
        dirs.setdefault(os.path.relpath(root, src), []).append((f, stored[h]))
sec, dest = [], []
for i, (d, fs) in enumerate(sorted(dirs.items())):
    t = target if d == '.' else target + '\\' + d.replace('/', '\\')
    dest.append(f'Firmware{i}=12,"{t}"')
    sec.append(f'[Firmware{i}]\n' + '\n'.join(f'"{f}"' if f == s else f'"{f}","{s}"' for f, s in fs) + '\n')
raw = open(inf, newline='').read()
nl = '\r\n' if '\r\n' in raw else '\n'
t = raw.replace('\r\n', '\n')


def put(mark, text):
    global t
    assert t.count(mark) == 1, mark
    t = t.replace(mark, text)


put(';@CopyFiles', '\n'.join(f'CopyFiles=Firmware{i}' for i in range(len(dirs))))
put(';@DestinationDirs', '\n'.join(dest))
put(';@SourceDisksFiles', '\n'.join(f'"{n}"=1,fw' for n in sorted(stored.values())))
open(inf, 'w', newline='').write((t.rstrip('\n') + '\n\n' + '\n'.join(sec)).replace('\n', nl))
print(' '.join('fw/' + n for n in sorted(stored.values())))
