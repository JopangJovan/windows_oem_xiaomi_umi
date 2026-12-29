import struct, sys, subprocess, shutil, os

sys.path.insert(0, '/ws/gpu-port/a690/patcher')
import patch_qcdx8280_umi as m

A = '/ws/gpu-port/a690/'
os.makedirs('/tmp/in')
[
    shutil.copy2(A + 'extracted/' + f, '/tmp/in/')
    for f in os.listdir(A + 'extracted')
    if os.path.isfile(A + 'extracted/' + f)
]
shutil.copy(A + 'extracted_ext/qcdxkmext8280_QRD.bin', '/tmp/in')
shutil.copy(A + 'patcher/smmu-original.sys', '/tmp/in/qcsmmu8250.sys')
print(
    subprocess.run(
        [
            'python3',
            A + 'patcher/patch_qcdx8280_umi.py',
            '--in',
            '/tmp/in',
            '--fw',
            '/ws/gpu-port/firmware',
            '--out',
            '/tmp/out',
        ],
        capture_output=True,
        text=True,
    )
)


def norm(b):
    d = bytearray(b)
    had = struct.unpack_from('<I', d, struct.unpack_from('<I', d, 0x3C)[0] + 24 + 112 + 32)[0]
    m.finish_pe(d)
    return bytes(d)


for f in sorted(os.listdir('/tmp/out')):
    r = A + 'pkg-disp/' + f if f != 'qcsmmu8250.sys' else '/ws/gpu-port/qcom-smmu/qcsmmu8250-umi.sys'
    if not os.path.exists(r):
        print('no reference', f)
        continue
    a, b = open('/tmp/out/' + f, 'rb').read(), open(r, 'rb').read()
    pe = f.endswith(('.sys', '.dll'))
    same = a == b or (pe and norm(a).rstrip(b'\0') == norm(b).rstrip(b'\0'))
    if not same and pe:
        x, y = bytearray(norm(a)), bytearray(norm(b))
        o = struct.unpack_from('<I', x, 0x3C)[0] + 88
        x[o : o + 4] = y[o : o + 4] = b'\0' * 4
        same = x.rstrip(b'\0') == y.rstrip(b'\0')
        same = same and 'same except checksum'
    if same is not True or f in [z['name'] for z in m.FILES] or f.endswith('inf'):
        print(f, 'IDENTICAL' if same is True else same)
print('missing in output:', set(os.listdir(A + 'pkg-disp')) - set(os.listdir('/tmp/out')))
b = bytearray(open('/tmp/in/qcdxkm8280.sys', 'rb').read())
b[0x5ED8] ^= 1
open('/tmp/in/qcdxkm8280.sys', 'wb').write(b)
r = subprocess.run(
    [
        'python3',
        A + 'patcher/patch_qcdx8280_umi.py',
        '--in',
        '/tmp/in',
        '--fw',
        '/ws/gpu-port/firmware',
        '--out',
        '/tmp/out2',
    ],
    capture_output=True,
    text=True,
)
print('damaged input:', r.returncode, r.stderr.strip(), os.path.exists('/tmp/out2'))
