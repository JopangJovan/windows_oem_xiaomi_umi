# qcsyscache: INF only, the .sys stays original.
# 1. Our DSDT has no register area for the memory channel detection; with IsChannelConfigurable=1 the driver reads address 0 (bugcheck 0x7E, +425C). Fixed table instead (as Qualcomm does for SM8250 v1).
# 2. With 0 the driver reads table LLCI (2 channels). umi has 4 LLCC banks; the size unit is 64 KB (register: 0x18 -> 0x1800 lines x 64 B x 4 banks = 1536 KB). So LLCI gets Qualcomm's LLCI4CH data,
#    and slices that Xiaomi's llcc-kona.c defines get Xiaomi's size (KB below).
import sys, re

KB = {
    1: 3072,
    2: 512,
    6: 1024,
    10: 1024,
    11: 1024,
    12: 1024,
    13: 1024,
    15: 1024,
    16: 3072,
    17: 512,
    22: 1024,
    23: 3072,
    24: 1024,
}
p = sys.argv[1] + '/qcsyscache8250.inf'
b = open(p, 'rb').read()
u = b[:2] == b'\xff\xfe'
t = b.decode('utf-16') if u else b.decode('latin1')
a = 'HKR,, "IsChannelConfigurable", %REG_DWORD%, 1'
assert t.count(a) == 1
t = t.replace(a, a[:-1] + '0')
L = [l for l in t.splitlines() if l.startswith('HKR') and '"LLCI"' in l]
C = [l for l in t.splitlines() if l.startswith('HKR') and '"LLCI4CH"' in l]
assert len(L) == len(C) == 1
v = [int(x, 16) for x in re.findall(r'0x([0-9A-Fa-f]{1,2})\b', C[0])]
assert len(v) == 510
n = 0
for i in range(17, 510, 17):
    if v[i + 1] in KB:
        v[i + 3] = KB[v[i + 1]] // 64
        n += 1
    if v[i + 1] in (11, 12):
        assert v[i + 15] == 0
        v[i + 15] = 1  # GPU: on at start (as 1 and 13); the GPU driver never asks for them on Adreno 650
assert n == len(KB), n
t = t.replace(L[0], 'HKR, Parameters, "LLCI", %REG_BINARY%, ' + ', '.join('0x%02X' % x for x in v))
t, k = re.subn(r'DriverVer(\s*)=[^\r\n]*', r'DriverVer\1= 12/28/2026, 1.0.2100.3', t)
assert k == 1
open(p, 'wb').write(t.encode('utf-16') if u else t.encode('latin1'))
