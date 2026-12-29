"""Builds umi-display.sys (inside umi-woa-dev, repo at /ws)."""

import subprocess, sys, shutil

sys.path.insert(0, '/ws/windows_oem_xiaomi_umi/Source/GPU/tools')
import build_kmd as b
from pathlib import Path

O = Path('/tmp/o')
O.mkdir(exist_ok=True)
ov = b.make_vfs_overlay(O)
src = Path('/ws/gpu-port/umi-display')
N = next((a[7:] for a in sys.argv if a.startswith('--inst=')), '')  # second copy for testing without a reboot
INST = ['-DLOGNAME=L"\\\\??\\\\C:\\\\umi-haptics\\\\umi-display%s.log"' % N]
f = [
    '--target=aarch64-pc-windows-msvc',
    '-ffreestanding',
    '-fno-stack-protector',
    '-O2',
    '-D_KERNEL_MODE',
    '-D_ARM64_',
    '-DARM64',
    '-DWINNT',
    '-D_WIN32_WINNT=0x0A00',
    '-DNTDDI_VERSION=0x0A000010',
    '-fms-extensions',
    '-fms-compatibility',
    '-D__ptr32=',
    '-D__ptr64=',
    f'-I{src}',
] + (['-DTEST_GUARD'] if '--release' not in sys.argv else [])
for p in (b.WDK_INC / 'km', b.WDK_INC / 'km/crt', b.WDK_INC / 'shared', b.SDK_INC / 'shared', b.SDK_INC / 'um'):
    f += ['-isystem', str(p)]
subprocess.run(
    [
        'clang',
        *f,
        '-ivfsoverlay',
        str(ov),
        '-Wall',
        '-Wno-unused-function',
        '-Wno-unused-variable',
        '-Wno-missing-braces',
        '-Wno-misleading-indentation',
        '-Wno-pragma-pack',
        '-Wno-ignored-attributes',
        '-Wno-unknown-pragmas',
        '-Wno-parentheses',
        '-Wno-multichar',
        '-c',
        str(src / 'umi-display.c'),
        *INST,
        '-o',
        '/tmp/o/u.obj',
    ],
    check=True,
)
L = b.WDK_LIB
subprocess.run(
    [
        'lld-link',
        '/driver',
        '/subsystem:native,10.00',
        '/osversion:10.0',
        '/version:10.0',
        '/dynamicbase',
        '/nxcompat',
        '/tsaware:no',
        '/machine:arm64',
        '/entry:DriverEntry',
        '/nodefaultlib',
        '/out:/tmp/o/u.sys',
        '/tmp/o/u.obj',
        *[f'{L}/{x}.lib' for x in ('ntoskrnl', 'hal', 'ntstrsafe', 'libcntpr', 'bufferoverflowfastfailk')],
    ],
    check=True,
)
subprocess.run(
    [
        'osslsigncode',
        'sign',
        '-certs',
        '/ws/tools/cert/umi-cs.crt',
        '-key',
        '/ws/tools/cert/umi-cs.key',
        '-h',
        'sha256',
        '-in',
        '/tmp/o/u.sys',
        '-out',
        '/tmp/umi-display.signed.sys',
    ],
    check=True,
)
shutil.copyfile('/tmp/umi-display.signed.sys', src / f'umi-display{N}.sys')
print('OK', (src / f'umi-display{N}.sys').stat().st_size)
