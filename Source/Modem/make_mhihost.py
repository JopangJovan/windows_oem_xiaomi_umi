#!/usr/bin/env python3
"""make_mhihost.py ORIGINAL OUT - Qualcomm's MhiHost.sys 18.52.1.3 with one changed number.
MhiHost asks the modem over channels 12/13 (MBIM) what it can do and waits up to 120 s before it shows the QMUX device. The firmware of the
Mi 10 does not serve MBIM, so every start lost two minutes and the modem's file requests at its start found nobody. Now it waits 1 s."""
import sys, hashlib
d = bytearray(open(sys.argv[1], 'rb').read())
assert hashlib.sha256(d).hexdigest().startswith(sys.argv[3] if len(sys.argv) > 3 else ''), 'other version'
old, new = bytes.fromhex('080f8052'), bytes.fromhex('28008052')       # mov w8, #0x78 -> mov w8, #1
ctx = old + bytes.fromhex('f40300f9')                                  # followed by str x20, [sp]
assert d.count(ctx) == 1, d.count(ctx)
i = d.index(ctx); d[i:i + 4] = new; open(sys.argv[2], 'wb').write(d); print('changed at file offset', hex(i))
