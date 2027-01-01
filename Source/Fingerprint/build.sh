#!/bin/bash
# Builds the signed fingerprint package into Source/Fingerprint/out. Run inside the umi-woa-dev container with the
# workspace at /ws:   bash /ws/windows_oem_xiaomi_umi/Source/Fingerprint/build.sh
set -eo pipefail
SRC=/ws/windows_oem_xiaomi_umi/Source
D=$SRC/Fingerprint
CERT=/ws/tools/cert/umi-cs
KM=/opt/wdk/c/Include/10.0.26100.0/km
SHARED=/opt/sdk/c/Include/10.0.26100.0/shared
KLIB=/opt/wdk/c/Lib/10.0.26100.0/km/ARM64
ULIB=/opt/sdk-arm64/c
UM=/opt/sdk/c/Include/10.0.26100.0
KMDF_INC=$(find /opt/wdk -type d -path '*wdf/kmdf/1.31' | head -1)
TMP=$(mktemp -d)
eval "$(sed -n '/^link_headers()/,/^}/p' $SRC/build.sh)"
link_headers
mkdir -p "$D/out" "$TMP/um"
cd "$D"

# kernel driver
clang --target=aarch64-pc-windows-msvc -fms-extensions -fms-compatibility -ffreestanding -O2 -Wno-everything \
    -D_ARM64_ -D_KERNEL_MODE -D__ptr32= -DNTDDI_VERSION=0x0A00000B -D_WIN32_WINNT=0x0A00 \
    -I "$TMP/inc" -I "$KM" -I "$KM/crt" -I "$SHARED" -c gfmatch.c -o "$TMP/gfmatch.obj"
lld-link /driver /subsystem:native,10.00 /osversion:10.0 /version:10.0 /tsaware:no /machine:arm64 /nodefaultlib \
    /dynamicbase /nxcompat /entry:DriverEntry /out:"$TMP/gfmatch.sys" "$TMP/gfmatch.obj" "$KLIB/ntoskrnl.lib" \
    "$KLIB/hal.lib" "$KLIB/libcntpr.lib" "$KLIB/ntstrsafe.lib" "$KLIB/bufferoverflowfastfailk.lib"

# adapter DLL and light helper (the SDK headers include each other in varying case: link what is missing)
user_obj() { # source, object, NTDDI
    local e h f
    for _ in $(seq 60); do
        e=$(clang --target=aarch64-pc-windows-msvc -fms-extensions -fms-compatibility -fms-compatibility-version=19.30 -w -O1 \
            -fno-builtin -fno-stack-protector -D_ARM64_ -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=$3 -I "$TMP/um" \
            -I "$KM/crt" -I $UM/um -I $UM/shared -I $UM/ucrt -c "$1" -o "$2" 2>&1) && return 0
        h=$(echo "$e" | grep -o "'[^']*' file not found" | head -1 | cut -d"'" -f2)
        f=$(find $UM -iname "$(basename "${h:-none}")" 2>/dev/null | head -1)
        [ -n "$h" ] && [ -n "$f" ] || break
        ln -sf "$f" "$TMP/um/$(basename "$h")"
    done
    echo "$e" | head -20
    return 1
}
libs() { for l in "$@"; do find $ULIB -ipath "*um/arm64/$l.lib" | head -1; done; }
user_obj gfbio.c "$TMP/gfbio.obj" 0x0A000000 # exactly version 3 of the adapter tables
lld-link /dll /noentry /integritycheck /machine:arm64 /nodefaultlib /export:WbioQuerySensorInterface \
    /export:WbioQueryEngineInterface /export:WbioQueryStorageInterface /out:"$TMP/gfbio.dll" "$TMP/gfbio.obj" \
    $(libs kernel32 advapi32 user32 wtsapi32)
user_obj gflight.c "$TMP/gflight.obj" 0x0A00000B
lld-link /subsystem:windows /entry:Entry /machine:arm64 /nodefaultlib /out:"$TMP/gflight.exe" "$TMP/gflight.obj" \
    $(libs kernel32 user32 gdi32)

rm -f out/*
sign() { osslsigncode sign -certs $CERT.crt -key $CERT.key -h sha256 "${@:3}" -in "$1" -out "$2" >/dev/null; }
sign "$TMP/gfmatch.sys" out/gfmatch.sys
sign "$TMP/gfbio.dll" out/gfbio.dll -ph # the Biometric Service wants page hashes
sign "$TMP/gflight.exe" out/gflight.exe
cp gfmatch.inf out/
(cd out && bash /ws/tools/generate-cat-file/gencat.sh -o "$TMP/gfmatch.cat" -h "ROOT\\GFMATCH" -O _v100_ARM64 -A 2:10.0 \
    gfmatch.inf gfmatch.sys gfbio.dll gflight.exe >/dev/null 2>&1)
sign "$TMP/gfmatch.cat" out/gfmatch.cat
ls -l out
