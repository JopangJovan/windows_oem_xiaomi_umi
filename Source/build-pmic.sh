#!/bin/bash
# Builds signed packages of umi-buttons and umi-battery (KMDF 1.31). Run inside umi-woa-dev with the repo at /ws. Output: Source/Buttons/out, Source/Battery/out
set -e
R=/ws/windows_oem_xiaomi_umi/Source; mkdir -p /tmp/src /tmp/inc; cp $R/umi_spmi_lock.h $R/Buttons/*.[ch] $R/Battery/*.c /tmp/src/; cd /tmp/src
WDK=/opt/wdk/c; KM=$WDK/Include/10.0.26100.0/km; SH=/opt/sdk/c/Include/10.0.26100.0/shared; LIB=$WDK/Lib/10.0.26100.0/km/ARM64; KI=$(find /opt/wdk -type d -path '*wdf/kmdf/1.31' | head -1); KL=$(find /opt/wdk -type d -ipath '*wdf/kmdf/arm64/1.31' | head -1)
ln -sf $SH/driverspecs.h /tmp/inc/DriverSpecs.h; ln -sf $SH/sdv_driverspecs.h /tmp/inc/sdv_driverspecs.h
for n in $(grep -rhoE '#include *[<"][^>"]+[>"]' $KI *.c | sed -E 's/.*[<"]([^>"]+)[>"]/\1/' | sort -u); do [ -e "$KI/$n" ] || { f=$(find $KI $KM $SH -maxdepth 1 -iname "$n" | head -1); [ -z "$f" ] || ln -sf "$f" "/tmp/inc/$n"; }; done
one() { # source, name, folder, hardware id, extra lib
 clang --target=aarch64-pc-windows-msvc -fms-extensions -fms-compatibility -fms-compatibility-version=19.30 -Wno-everything -Wincompatible-pointer-types -Wimplicit-function-declaration -Wuninitialized -Wno-invalid-token-paste -ffreestanding -O2 -DKMDF_VERSION_MAJOR=1 -DKMDF_VERSION_MINOR=31 -DKMDF_MINIMUM_VERSION_REQUIRED=31 -D_ARM64_ -D_KERNEL_MODE -D__ptr32= -DNTDDI_VERSION=0x0A00000B -D_WIN32_WINNT=0x0A00 -I /tmp/inc -I $KM -I $KM/crt -I $SH -I $KI -c $1 -o $2.obj
 lld-link /driver /subsystem:native,10.00 /osversion:10.0 /version:10.0 /dynamicbase /nxcompat /tsaware:no /machine:arm64 /entry:FxDriverEntry /nodefaultlib /out:/tmp/$2.sys $2.obj $KL/wdfdriverentry.lib $KL/wdfldr.lib $LIB/ntoskrnl.lib $LIB/hal.lib $LIB/$5 $LIB/libcntpr.lib $LIB/ntstrsafe.lib $LIB/bufferoverflowfastfailk.lib
 S="osslsigncode sign -certs /ws/tools/cert/umi-cs.crt -key /ws/tools/cert/umi-cs.key -h sha256"; O=$R/$3/out; rm -rf $O; mkdir -p $O
 $S -in /tmp/$2.sys -out $O/$2.sys >/dev/null; cp $R/$3/$2.inf $O/; cd $O; /ws/tools/generate-cat-file/gencat.sh -o /tmp/$2.cat -h "$4" -O _v100_ARM64 -A 2:10.0 $2.inf $2.sys >/dev/null 2>&1; $S -in /tmp/$2.cat -out $O/$2.cat >/dev/null; ls -l $O; cd /tmp/src
}
one umi-buttons.c umi-buttons Buttons 'ACPI\UMI0004' vhfkm.lib
one umi_battery.c umi-battery Battery 'ACPI\UMI0006' battc.lib
