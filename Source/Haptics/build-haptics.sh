#!/bin/bash
# Builds umi-haptics.sys (KMDF 1.31 + Microsoft's HwNClx vibration class extension). Run inside umi-woa-dev with the repo at /ws. Output: Source/Haptics/out
set -e
D=/ws/windows_oem_xiaomi_umi/Source/Haptics
mkdir -p /tmp/src /tmp/inc; cp $D/umi_haptics.c /tmp/src/; cp $D/../umi_spb.h /tmp/; cd /tmp/src
WDK=/opt/wdk/c; KM=$WDK/Include/10.0.26100.0/km; SH=/opt/sdk/c/Include/10.0.26100.0/shared; LIB=$WDK/Lib/10.0.26100.0/km/ARM64; KI=$(find /opt/wdk -type d -path '*wdf/kmdf/1.31' | head -1); KL=$(find /opt/wdk -type d -ipath '*wdf/kmdf/arm64/1.31' | head -1)
ln -sf $SH/driverspecs.h /tmp/inc/DriverSpecs.h; ln -sf $SH/sdv_driverspecs.h /tmp/inc/sdv_driverspecs.h
for n in $(grep -rhoE '#include *[<"][^>"]+[>"]' $KI | sed -E 's/.*[<"]([^>"]+)[>"]/\1/' | sort -u); do [ -e "$KI/$n" ] || { f=$(find $KI $KM $SH -maxdepth 1 -iname "$n" | head -1); [ -z "$f" ] || ln -sf "$f" "/tmp/inc/$n"; }; done
clang --target=aarch64-pc-windows-msvc -fms-extensions -fms-compatibility -fms-compatibility-version=19.30 -Wno-everything -Wincompatible-pointer-types -Wimplicit-function-declaration -Wuninitialized -Wno-invalid-token-paste -ffreestanding -O2 -DKMDF_VERSION_MAJOR=1 -DKMDF_VERSION_MINOR=31 -DKMDF_MINIMUM_VERSION_REQUIRED=31 -D_ARM64_ -D_KERNEL_MODE -D__ptr32= -DNTDDI_VERSION=0x0A00000B -D_WIN32_WINNT=0x0A00 -I /tmp/inc -I $KM -I $KM/crt -I $SH -I $KI -c umi_haptics.c -o h.obj
lld-link /driver /subsystem:native,10.00 /osversion:10.0 /version:10.0 /dynamicbase /nxcompat /tsaware:no /machine:arm64 /entry:FxDriverEntry /nodefaultlib /out:/tmp/umi-haptics.sys h.obj $LIB/mshwnclxstub.lib $KL/wdfdriverentry.lib $KL/wdfldr.lib $LIB/ntoskrnl.lib $LIB/hal.lib $LIB/vhfkm.lib $LIB/libcntpr.lib $LIB/ntstrsafe.lib $LIB/bufferoverflowfastfailk.lib
rm -f /tmp/umi-haptics.signed.sys; osslsigncode sign -certs /ws/tools/cert/umi-cs.crt -key /ws/tools/cert/umi-cs.key -h sha256 -in /tmp/umi-haptics.sys -out /tmp/umi-haptics.signed.sys | tail -1
mkdir -p $D/out; cp -f /tmp/umi-haptics.signed.sys $D/out/umi-haptics.sys; cp $D/umi-haptics.inf $D/out/; ls -l $D/out
cd $D/out; rm -rf fw umi-haptics.cat /tmp/h.cat; FW=$(python3 /ws/windows_oem_xiaomi_umi/Source/add_firmware.py umi-haptics.inf /ws/soc-port/fw/haptics umi-haptics); bash /ws/tools/generate-cat-file/gencat.sh -o umi-haptics.cat -h 'ACPI\UMI000A' -O _v100_ARM64 -A 2:10.0 umi-haptics.inf umi-haptics.sys $FW >/dev/null; osslsigncode sign -certs /ws/tools/cert/umi-cs.crt -key /ws/tools/cert/umi-cs.key -h sha256 -in umi-haptics.cat -out /tmp/h.cat | tail -1; cp /tmp/h.cat umi-haptics.cat
