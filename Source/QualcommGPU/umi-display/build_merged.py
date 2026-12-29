"""Builds the helper code that merge_pe.py appends to qcdxkm8280.sys: display + video translation, video power, system cache, GPU power. Inside umi-woa-dev, repo at /ws. Output /tmp/o/helper.sys"""

import subprocess, sys

sys.path.insert(0, '/ws/windows_oem_xiaomi_umi/Source/GPU/tools')
import build_kmd as b
from pathlib import Path

O = Path('/tmp/o')
O.mkdir(exist_ok=True)
ov = b.make_vfs_overlay(O)
G = Path('/ws/gpu-port')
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
    '-DUMI_MERGED',
    '-ivfsoverlay',
    str(ov),
]
for p in (b.WDK_INC / 'km', b.WDK_INC / 'km/crt', b.WDK_INC / 'shared', b.SDK_INC / 'shared', b.SDK_INC / 'um'):
    f += ['-isystem', str(p)]
log = lambda n: '-DLOGNAME=L"\\\\SystemRoot\\\\Temp\\\\umi-%s.log"' % n
for src, obj, x in (
    (
        G / 'umi-display/umi-display.c',
        'disp',
        [
            log('display'),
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
        ],
    ),
    (G / 'umi-cpufreq/vidpwr.c', 'vid', ['-w', log('vidpwr'), '-DDriverEntry=VidPwrEntry']),
    (G / 'gpu-power/pipagpu.c', 'pwr', ['-w', '-DDriverEntry=GpuPwrEntry']),
):
    subprocess.run(['clang', *f, f'-I{src.parent}', *x, '-c', str(src), '-o', f'/tmp/o/{obj}.obj'], check=True)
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
        '/entry:MergedEntry',
        '/nodefaultlib',
        '/out:/tmp/o/helper.sys',
        *[f'/tmp/o/{x}.obj' for x in ('disp', 'vid', 'pwr')],
        *[f'{b.WDK_LIB}/{x}.lib' for x in ('ntoskrnl', 'hal', 'ntstrsafe', 'libcntpr', 'bufferoverflowfastfailk')],
    ],
    check=True,
)
print('[+] helper code built')
