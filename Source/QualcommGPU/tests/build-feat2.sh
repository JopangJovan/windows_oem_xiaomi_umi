#!/bin/bash
# feat2.exe [loops] [x = also probe D3D12]. Run inside umi-woa-dev with the repo at /ws.
set -e
mkdir -p /tmp/i; I=/opt/sdk/c/Include/10.0.26100.0; L=/opt/sdk-arm64/c
ln -sf $I/shared/driverspecs.h /tmp/i/DriverSpecs.h; ln -sf $I/shared/sdv_driverspecs.h /tmp/i/sdv_driverspecs.h; ln -sf $I/um/ole2.h /tmp/i/Ole2.h
for f in $I/um/*.h $I/shared/*.h; do b=$(basename $f); l=$(echo $b | tr A-Z a-z); [ $b = $l ] || ln -sf $f /tmp/i/$l; done
for n in $(seq 40); do E=$(clang --target=aarch64-pc-windows-msvc -fms-extensions -fms-compatibility -fms-compatibility-version=19.30 -w -O2 -fno-builtin -fno-stack-protector -D_ARM64_  -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A00000B -I /tmp/i -I /opt/wdk/c/Include/10.0.26100.0/km/crt -I $I/um -I $I/shared -I $I/ucrt -c /ws/gpu-port/d3dtest/feat2.c -o /tmp/t.obj 2>&1) && break
  M=$(echo "$E" | sed -n "s/.*fatal error: '\\(.*\\)' file not found.*/\\1/p" | head -1); [ -n "$M" ] || { echo "$E" | head -30; exit 1; }
  F=$(find $I -iname "$(basename "$M")" | head -1); [ -n "$F" ] || { echo "missing header $M"; exit 1; }; ln -sf "$F" "/tmp/i/$M"
done
lld-link /subsystem:console /machine:arm64 /entry:start /nodefaultlib /out:/ws/gpu-port/d3dtest/feat2.exe /tmp/t.obj $(for l in kernel32 user32 d3d11 dxgi d3dcompiler shlwapi ntdll; do find $L/um/arm64 -iname $l.lib | head -1; done)
ls -l /ws/gpu-port/d3dtest/feat2.exe
