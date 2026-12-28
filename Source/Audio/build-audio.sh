#!/bin/bash
# Builds the signed umi-audio package. Run inside umi-woa-dev with the repo at /ws. Output: Source/Audio/out
# (UMI_ULTRA_TEST adds the command file C:\umi-haptics\ultra.txt for ultrasound tests; never in a release)
set -e; R=/ws/windows_oem_xiaomi_umi/Source/Audio; rm -rf /tmp/n; mkdir -p /tmp/n /tmp/inc; cp $R/*.{c,h,cpp} /tmp/n/; cd /tmp/n
KM=/opt/wdk/c/Include/10.0.26100.0/km; SH=/opt/sdk/c/Include/10.0.26100.0/shared; LIB=/opt/wdk/c/Lib/10.0.26100.0/km/ARM64
ln -sf $SH/driverspecs.h /tmp/inc/DriverSpecs.h; ln -sf $SH/sdv_driverspecs.h /tmp/inc/sdv_driverspecs.h
F="${ULTRA_TEST:+-DUMI_ULTRA_TEST} --target=aarch64-pc-windows-msvc -fms-extensions -fms-compatibility -fms-compatibility-version=19.30 -Wno-everything -Wincompatible-pointer-types -Wimplicit-function-declaration -Wuninitialized -ffreestanding -O2 -D_ARM64_ -D_KERNEL_MODE -D__ptr32= -DNTDDI_VERSION=0x0A00000B -D_WIN32_WINNT=0x0A00 -I /tmp/inc -I . -I $KM -I $KM/crt -I $SH"
for f in umi_adsp umi_cs35l41 umi_sound umi_mic; do clang $F -c $f.c -o $f.obj; done   # umi_mic.c includes umi_ultra.c
clang++ $F -fno-exceptions -fno-rtti -fno-threadsafe-statics -c umi_wavert.cpp -o umi_wavert.obj
lld-link /driver /subsystem:native,10.00 /osversion:10.0 /version:10.0 /dynamicbase /nxcompat /tsaware:no /machine:arm64 /entry:DriverEntry /nodefaultlib /out:/tmp/s.sys *.obj $LIB/portcls.lib $LIB/stdunk.lib $LIB/ksguid.lib $LIB/ntoskrnl.lib $LIB/hal.lib $LIB/libcntpr.lib $LIB/bufferoverflowfastfailk.lib
S="osslsigncode sign -certs /ws/tools/cert/umi-cs.crt -key /ws/tools/cert/umi-cs.key -h sha256"; O=$R/out; rm -rf $O; mkdir -p $O; $S -in /tmp/s.sys -out $O/umi-audio.sys | tail -1; cp $R/umi-audio.inf $O/; cd $O; FW=$(python3 /ws/windows_oem_xiaomi_umi/Source/add_firmware.py umi-audio.inf /ws/soc-port/fw/audio umi-audio)
/ws/tools/generate-cat-file/gencat.sh -o /tmp/s.cat -h 'ACPI\UMI0005' -O _v100_ARM64 -A 2:10.0 umi-audio.inf umi-audio.sys $FW >/dev/null; $S -in /tmp/s.cat -out umi-audio.cat | tail -1; ls -l
