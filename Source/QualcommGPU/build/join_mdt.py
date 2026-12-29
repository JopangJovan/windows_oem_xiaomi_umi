#!/usr/bin/env python3
"""Join a split Qualcomm image (name.mdt + name.bNN) into one .mbn. No byte is changed: every segment goes to its ELF file offset."""

import struct, sys
from pathlib import Path

src, out = Path(sys.argv[1]), Path(sys.argv[2])
mdt = src.read_bytes()
assert mdt[:4] == b'\x7fELF'
c64 = mdt[4] == 2
if c64:
    phoff, (phs, phn) = struct.unpack_from('<Q', mdt, 32)[0], struct.unpack_from('<HH', mdt, 54)
else:
    phoff, (phs, phn) = struct.unpack_from('<I', mdt, 28)[0], struct.unpack_from('<HH', mdt, 42)
img = bytearray()
for i in range(phn):
    o = phoff + i * phs
    if c64:
        t, fl, off, va, pa, fsz, msz, al = struct.unpack_from('<IIQQQQQQ', mdt, o)
    else:
        t, off, va, pa, fsz, msz, fl, al = struct.unpack_from('<IIIIIIII', mdt, o)
    print(f'seg {i:2} type={t} flags={fl:08x} off={off:#x} pa={pa:#x} file={fsz:#x} mem={msz:#x}')
    if not fsz:
        continue
    d = src.with_suffix(f'.b{i:02}').read_bytes()
    assert len(d) == fsz, (i, len(d), fsz)
    if len(img) < off + fsz:
        img += bytes(off + fsz - len(img))
    img[off : off + fsz] = d
out.write_bytes(img)
print('written', out, len(img))
