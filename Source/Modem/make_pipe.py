#!/usr/bin/env python3
"""qcqmuxpcie.sys -> the same MHI pipe driver on another channel pair instead of 14/15 (QMUX): 20 = IPC router (default), 10 = file system.
Only the two channel numbers in the pipe settings change (tx = argument 3, rx = tx + 1). The signature must be renewed.
"""

import sys, hashlib

SHA = '17ba6cadef74e409a8fec397973e197b21f1ead9cfdb0cb995857ade1f1eaecf'
d = bytearray(open(sys.argv[1], 'rb').read())
if hashlib.sha256(d).hexdigest() != SHA:
    sys.exit('this is not the qcqmuxpcie.sys from package 200.0.29.0')
if d[0x1DBC:0x1DC0] != bytes.fromhex('050f100e'):
    sys.exit('settings not found')
tx = int(sys.argv[3]) if len(sys.argv) > 3 else 20
d[0x1DBD], d[0x1DBF] = tx + 1, tx
open(sys.argv[2], 'wb').write(d)
