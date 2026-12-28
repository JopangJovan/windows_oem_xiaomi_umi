"""patch_qcgpio.py <dir>: qcgpio finds the register area of a pin by reading five places in turn: +0x500000, +0x100000, +0xD00000, +0x900000, +0xD1E000. On the Mi 10 there is nothing at +0xD00000: the read returns 0 and a
bus error follows (0x124, tested alone 2026-12-27 19:12). Entries 3 and 4 are swapped, so every real pin (180 of 180) is found before that place is read. Nothing else uses the order."""
import sys, struct, glob
p = sys.argv[1] + '/qcgpio.sys'; b = bytearray(open(p, 'rb').read()); o = struct.pack('<5I', 0x500000, 0x100000, 0xD00000, 0x900000, 0xD1E000); assert b.count(o) == 1
i = b.find(o); b[i:i+20] = struct.pack('<5I', 0x500000, 0x100000, 0x900000, 0xD00000, 0xD1E000); open(p, 'wb').write(b)
f = glob.glob(sys.argv[1] + '/*.inf')[0]; r = open(f, 'rb').read(); e = 'utf-16' if r[:2] in (b'\xff\xfe', b'\xfe\xff') else 'latin1'; t = r.decode(e)
import re; t, n = re.subn(r'(DriverVer\s*=\s*)[^\r\n;]+', r'\g<1>12/27/2026,1.0.2100.1', t); assert n == 1; open(f, 'wb').write(t.encode(e)); print('qcgpio: search order corrected at', hex(i))
