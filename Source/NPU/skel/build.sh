#!/bin/bash
set -e; cd /ws/windows_oem_xiaomi_umi/Source/NPU/skel; clang --target=hexagon-unknown-elf -mv66 -mhvx=v66 -mhvx-length=128B -O2 -fPIC -G0 -ffreestanding -fno-builtin -fvisibility=hidden -Wall -c umi_npu_skel.c -o /tmp/s.o
ld.lld -shared --hash-style=sysv -z max-page-size=4096 -z norelro -Bsymbolic -T dsp.ld -soname libumi_npu_skel.so /tmp/s.o -o libumi_npu_skel.so
python3 - <<'P'
import struct
f='libumi_npu_skel.so'; d=bytearray(open(f,'rb').read())      # DT_SONAME -> DT_HEXAGON_VER 3, as in Qualcomm's own libraries
ph,=struct.unpack_from('<I',d,28); n,=struct.unpack_from('<H',d,44)
for i in range(n):
    ty,off,va,pa,fs=struct.unpack_from('<5I',d,ph+32*i)
    if ty==2:
        for o in range(off,off+fs,8):
            if struct.unpack_from('<I',d,o)[0]==14: struct.pack_into('<II',d,o,0x70000001,3); print('version tag set'); break
open(f,'wb').write(d)
P
llvm-readelf -ldW --dyn-syms libumi_npu_skel.so | grep -vE "ABI|Magic|OS/|Size of|Number|Start|Section"
