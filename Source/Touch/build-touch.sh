#!/bin/bash
# Builds umi-touch.sys + .cat (KMDF 1.31). Run inside umi-woa-dev with the repo at /ws. Output: /ws/windows_oem_xiaomi_umi/Source/Touch/out
set -e
mkdir -p /tmp/src /tmp/inc; cp /ws/windows_oem_xiaomi_umi/Source/Touch/umi_touch.c /tmp/src/; cp /ws/windows_oem_xiaomi_umi/Source/umi_spb.h /tmp/; cd /tmp/src
WDK=/opt/wdk/c; KM=$WDK/Include/10.0.26100.0/km; SH=/opt/sdk/c/Include/10.0.26100.0/shared; LIB=$WDK/Lib/10.0.26100.0/km/ARM64; KI=$(find /opt/wdk -type d -path '*wdf/kmdf/1.31' | head -1); KL=$(find /opt/wdk -type d -ipath '*wdf/kmdf/arm64/1.31' | head -1)
ln -sf $SH/driverspecs.h /tmp/inc/DriverSpecs.h; ln -sf $SH/sdv_driverspecs.h /tmp/inc/sdv_driverspecs.h
for n in $(grep -rhoE '#include *[<"][^>"]+[>"]' $KI | sed -E 's/.*[<"]([^>"]+)[>"]/\1/' | sort -u); do [ -e "$KI/$n" ] || { f=$(find $KI $KM $SH -maxdepth 1 -iname "$n" | head -1); [ -z "$f" ] || ln -sf "$f" "/tmp/inc/$n"; }; done
clang --target=aarch64-pc-windows-msvc -fms-extensions -fms-compatibility -fms-compatibility-version=19.30 -w -Wno-invalid-token-paste -ffreestanding -O2 -DKMDF_VERSION_MAJOR=1 -DKMDF_VERSION_MINOR=31 -DKMDF_MINIMUM_VERSION_REQUIRED=31 -D_ARM64_ -D_KERNEL_MODE -D__ptr32= -DNTDDI_VERSION=0x0A00000B -D_WIN32_WINNT=0x0A00 -I /tmp/inc -I $KM -I $KM/crt -I $SH -I $KI -c umi_touch.c -o t.obj
lld-link /driver /subsystem:native,10.00 /osversion:10.0 /version:10.0 /dynamicbase /nxcompat /tsaware:no /machine:arm64 /entry:FxDriverEntry /nodefaultlib /out:/tmp/umi-touch.sys t.obj $KL/wdfdriverentry.lib $KL/wdfldr.lib $LIB/ntoskrnl.lib $LIB/hal.lib $LIB/vhfkm.lib $LIB/libcntpr.lib $LIB/ntstrsafe.lib $LIB/bufferoverflowfastfailk.lib
rm -f /tmp/umi-touch.signed.sys; osslsigncode sign -certs /ws/tools/cert/umi-cs.crt -key /ws/tools/cert/umi-cs.key -h sha256 -in /tmp/umi-touch.sys -out /tmp/umi-touch.signed.sys | tail -1
mkdir -p /ws/windows_oem_xiaomi_umi/Source/Touch/out; cp -f /tmp/umi-touch.signed.sys /ws/windows_oem_xiaomi_umi/Source/Touch/out/umi-touch.sys; ls -l /ws/windows_oem_xiaomi_umi/Source/Touch/out
