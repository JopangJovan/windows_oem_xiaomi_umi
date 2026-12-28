#!/bin/bash
# Inside umi-woa-dev, repo at /ws. Output npu/cdsptest.sys
set -e; rm -rf /tmp/n; mkdir -p /tmp/n /tmp/inc; cp /ws/npu/*.c /ws/windows_oem_xiaomi_umi/Source/Sensors/umi_sensors.h /tmp/n/; cd /tmp/n
KM=/opt/wdk/c/Include/10.0.26100.0/km; SH=/opt/sdk/c/Include/10.0.26100.0/shared; LIB=/opt/wdk/c/Lib/10.0.26100.0/km/ARM64
ln -sf $SH/driverspecs.h /tmp/inc/DriverSpecs.h; ln -sf $SH/sdv_driverspecs.h /tmp/inc/sdv_driverspecs.h
for f in umi_cdsp cdsp_rpc cdsptest; do clang --target=aarch64-pc-windows-msvc -fms-extensions -fms-compatibility -fms-compatibility-version=19.30 -Wno-everything -Wincompatible-pointer-types -Wimplicit-function-declaration -Wuninitialized -ffreestanding -O2 -D_ARM64_ -D_KERNEL_MODE -D__ptr32= -DNTDDI_VERSION=0x0A00000B -D_WIN32_WINNT=0x0A00 -I /tmp/inc -I . -I $KM -I $KM/crt -I $SH -c $f.c -o $f.obj; done
lld-link /driver /subsystem:native,10.00 /osversion:10.0 /version:10.0 /dynamicbase /nxcompat /tsaware:no /machine:arm64 /entry:DriverEntry /nodefaultlib /out:/tmp/n/u.sys *.obj $LIB/ntoskrnl.lib $LIB/hal.lib $LIB/ntstrsafe.lib $LIB/libcntpr.lib $LIB/bufferoverflowfastfailk.lib
osslsigncode sign -certs /ws/tools/cert/umi-cs.crt -key /ws/tools/cert/umi-cs.key -h sha256 -in u.sys -out s.sys | tail -1; cp -f s.sys /ws/npu/cdsptest.sys; ls -l /ws/npu/cdsptest.sys
