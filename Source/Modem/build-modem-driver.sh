#!/bin/bash
# Builds the qcipcmux package (KMDF 1.31, signed .sys + .cat). Run inside umi-woa-dev with the repo at /ws. Output: /ws/windows_oem_xiaomi_umi/Source/Modem/out
set -e
mkdir -p /tmp/src /tmp/inc; cp /ws/windows_oem_xiaomi_umi/Source/Modem/*.c /ws/windows_oem_xiaomi_umi/Source/Modem/*.inc /tmp/src/; cd /tmp/src
WDK=/opt/wdk/c; KM=$WDK/Include/10.0.26100.0/km; SH=/opt/sdk/c/Include/10.0.26100.0/shared; LIB=$WDK/Lib/10.0.26100.0/km/ARM64; KI=$(find /opt/wdk -type d -path '*wdf/kmdf/1.31' | head -1); KL=$(find /opt/wdk -type d -ipath '*wdf/kmdf/arm64/1.31' | head -1)
ln -sf $SH/driverspecs.h /tmp/inc/DriverSpecs.h; ln -sf $SH/sdv_driverspecs.h /tmp/inc/sdv_driverspecs.h
for n in $(grep -rhoE '#include *[<"][^>"]+[>"]' $KI | sed -E 's/.*[<"]([^>"]+)[>"]/\1/' | sort -u); do [ -e "$KI/$n" ] || { f=$(find $KI $KM $SH -maxdepth 1 -iname "$n" | head -1); [ -z "$f" ] || ln -sf "$f" "/tmp/inc/$n"; }; done
for m in qcipcmux qcmdmefs; do
clang --target=aarch64-pc-windows-msvc -fms-extensions -fms-compatibility -fms-compatibility-version=19.30 -Wall -Wno-unused -Wno-unknown-pragmas -Wno-ignored-pragma-intrinsic -Wno-microsoft -Wno-pragma-pack -Wno-ignored-attributes -Wno-ignored-pragmas -Wno-macro-redefined -Wno-extern-c-compat -Wno-missing-braces -Wno-multichar -Wno-four-char-constants -Wno-switch -Wno-comment -Wno-expansion-to-defined -Wno-nonportable-include-path -Wno-invalid-token-paste -ffreestanding -O2 -DKMDF_VERSION_MAJOR=1 -DKMDF_VERSION_MINOR=31 -DKMDF_MINIMUM_VERSION_REQUIRED=31 -D_ARM64_ -D_KERNEL_MODE -D__ptr32= -DNTDDI_VERSION=0x0A00000B -D_WIN32_WINNT=0x0A00 -I /tmp/inc -I $KM -I $KM/crt -I $SH -I $KI -c $m.c -o t.obj
lld-link /driver /subsystem:native,10.00 /osversion:10.0 /version:10.0 /dynamicbase /nxcompat /tsaware:no /machine:arm64 /entry:FxDriverEntry /nodefaultlib /out:/tmp/$m.sys t.obj $KL/wdfdriverentry.lib $KL/wdfldr.lib $LIB/ntoskrnl.lib $LIB/wdmsec.lib $LIB/hal.lib $LIB/libcntpr.lib $LIB/ntstrsafe.lib $LIB/bufferoverflowfastfailk.lib
rm -f /tmp/$m.signed.sys; osslsigncode sign -certs /ws/tools/cert/umi-cs.crt -key /ws/tools/cert/umi-cs.key -h sha256 -in /tmp/$m.sys -out /tmp/$m.signed.sys | tail -1
done
O=/ws/windows_oem_xiaomi_umi/Source/Modem/out; rm -rf $O; mkdir -p $O; for m in qcipcmux qcmdmefs; do cp /tmp/$m.signed.sys $O/$m.sys; done; cp /ws/windows_oem_xiaomi_umi/Source/Modem/qcipcmux.inf $O/; cd $O
for p in 20:qcipcpipe 10:qcefspipe; do ch=${p%:*}; out=${p#*:}
python3 /ws/windows_oem_xiaomi_umi/Source/Modem/make_pipe.py /ws/soc-port/modem-fw/qcqmuxpcie.sys /tmp/pipe.sys $ch
rm -f /tmp/pipe0.sys; osslsigncode remove-signature -in /tmp/pipe.sys -out /tmp/pipe0.sys | tail -1
rm -f $out.sys; osslsigncode sign -certs /ws/tools/cert/umi-cs.crt -key /ws/tools/cert/umi-cs.key -h sha256 -in /tmp/pipe0.sys -out $out.sys | tail -1
done
FW=$(python3 /ws/windows_oem_xiaomi_umi/Source/add_firmware.py qcipcmux.inf /ws/soc-port/fw/modem_pr 'DriverData\Qualcomm\rfs\readonly\firmware\image\modem_pr')
bash /ws/tools/generate-cat-file/gencat.sh -o /tmp/b.cat -h '{3a4d657c-0a42-4501-9627-ba1b76ffc39d}\QcQmux_MSFT_AR' -O _v100_ARM64 -A 2:10.0 qcipcmux.inf qcipcmux.sys qcipcpipe.sys qcmdmefs.sys qcefspipe.sys $FW >/dev/null; rm -f /tmp/bs.cat
osslsigncode sign -certs /ws/tools/cert/umi-cs.crt -key /ws/tools/cert/umi-cs.key -h sha256 -in /tmp/b.cat -out /tmp/bs.cat | tail -1; cp /tmp/bs.cat qcipcmux.cat; ls -l
