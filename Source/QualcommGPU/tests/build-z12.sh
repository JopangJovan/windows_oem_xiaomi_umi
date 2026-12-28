#!/bin/bash
# z12.exe [loops] [x = also probe D3D12]. Run inside umi-woa-dev with the repo at /ws.
set -e
mkdir -p /tmp/i; I=/opt/sdk/c/Include/10.0.26100.0; L=/opt/sdk-arm64/c
ln -sf $I/shared/driverspecs.h /tmp/i/DriverSpecs.h; ln -sf $I/shared/sdv_driverspecs.h /tmp/i/sdv_driverspecs.h; ln -sf $I/um/ole2.h /tmp/i/Ole2.h
for f in $I/um/*.h $I/shared/*.h; do b=$(basename $f); l=$(echo $b | tr A-Z a-z); [ $b = $l ] || ln -sf $f /tmp/i/$l; done
for V in "aarch64 arm64 z12.exe -D_ARM64_" "x86_64 x64 z12x64.exe -D_AMD64_"; do set -- $V; T=$1; M2=$2; OUT=$3; DEF=$4
for n in $(seq 40); do E=$(clang --target=$T-pc-windows-msvc -fms-extensions -fms-compatibility -fms-compatibility-version=19.30 -w -O2 -fno-builtin -fno-stack-protector $DEF  -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A00000B -I /tmp/i -I /opt/wdk/c/Include/10.0.26100.0/km/crt -I $I/um -I $I/shared -I $I/ucrt -c /ws/gpu-port/d3dtest/z12.c -o /tmp/t.obj 2>&1) && break
  M=$(echo "$E" | sed -n "s/.*fatal error: '\\(.*\\)' file not found.*/\\1/p" | head -1); [ -n "$M" ] || { echo "$E" | head -30; exit 1; }
  F=$(find $I -iname "$(basename "$M")" | head -1); [ -n "$F" ] || { echo "missing header $M"; exit 1; }; ln -sf "$F" "/tmp/i/$M"
done
if [ $T = x86_64 ]; then for x in "kernel32 ExitProcess GetCommandLineA GetStdHandle WriteFile LoadLibraryA GetProcAddress Sleep QueryPerformanceCounter QueryPerformanceFrequency IsBadReadPtr VirtualQuery GetModuleHandleA VirtualProtect FlushInstructionCache GetCurrentProcess" "user32 wvsprintfA" "d3d12 D3D12CreateDevice D3D12SerializeRootSignature"; do set -- $x; n=$1; shift; { echo "LIBRARY $n.dll"; echo EXPORTS; printf '%s\n' "$@"; } > /tmp/$n.def; $(ls /usr/bin/llvm-dlltool* /usr/lib/llvm*/bin/llvm-dlltool 2>/dev/null | head -1) -m i386:x86-64 -d /tmp/$n.def -l /tmp/$n.lib; done; LL="/tmp/kernel32.lib /tmp/user32.lib /tmp/d3d12.lib"; else LL=$(for l in kernel32 user32 d3d12; do find $L/um/arm64 -iname $l.lib | head -1; done); fi
lld-link /subsystem:console /machine:$M2 /entry:start /nodefaultlib /out:/ws/gpu-port/d3dtest/$OUT /tmp/t.obj $LL
done
ls -l /ws/gpu-port/d3dtest/z12*.exe
