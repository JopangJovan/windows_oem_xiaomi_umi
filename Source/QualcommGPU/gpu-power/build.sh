#!/bin/bash
# Builds umi-gpupwr.sys from woa-pipa's pipagpu.c (GPU CX power + Xiaomi a650_zap staging). Run inside umi-woa-dev.
set -e
mkdir -p /tmp/gp /tmp/inc; cp /ws/gpu-port/gpu-power/pipagpu* /tmp/gp/; cd /tmp/gp
KM=/opt/wdk/c/Include/10.0.26100.0/km; SH=/opt/sdk/c/Include/10.0.26100.0/shared; LIB=/opt/wdk/c/Lib/10.0.26100.0/km/ARM64
ln -sf $SH/driverspecs.h /tmp/inc/DriverSpecs.h; ln -sf $SH/sdv_driverspecs.h /tmp/inc/sdv_driverspecs.h
clang --target=aarch64-pc-windows-msvc -fms-extensions -fms-compatibility -fms-compatibility-version=19.30 -w -Wno-invalid-token-paste -ffreestanding -O2 -D_ARM64_ -D_KERNEL_MODE -D__ptr32= -DNTDDI_VERSION=0x0A00000B -D_WIN32_WINNT=0x0A00 -I /tmp/inc -I . -I $KM -I $KM/crt -I $SH -c pipagpu.c -o p.obj
lld-link /driver /subsystem:native,10.00 /osversion:10.0 /version:10.0 /dynamicbase /nxcompat /tsaware:no /machine:arm64 /entry:DriverEntry /nodefaultlib /out:/tmp/u.sys p.obj $LIB/ntoskrnl.lib $LIB/hal.lib $LIB/ntstrsafe.lib $LIB/libcntpr.lib $LIB/bufferoverflowfastfailk.lib
osslsigncode sign -certs /ws/tools/cert/umi-cs.crt -key /ws/tools/cert/umi-cs.key -h sha256 -in /tmp/u.sys -out /tmp/umi-gpupwr.signed.sys | tail -1
cp -f /tmp/umi-gpupwr.signed.sys /ws/gpu-port/gpu-power/umi-gpupwr.sys; ls -l /ws/gpu-port/gpu-power/umi-gpupwr.sys
