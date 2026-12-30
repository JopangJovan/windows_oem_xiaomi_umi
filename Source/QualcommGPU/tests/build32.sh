#!/bin/bash
# build32.sh NAME... : builds NAME.c as 32-bit programs, NAME-arm32.exe and NAME-x86.exe. Run inside umi-woa-dev with the workspace at /ws.
# The Windows SDK has no 32-bit ARM libraries any more, so the import libraries are made from the functions a program really uses.
set -eo pipefail
D=/ws/gpu-port/d3dtest
I=/opt/sdk/c/Include/10.0.26100.0
CRT=/opt/wdk/c/Include/10.0.26100.0/km/crt
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
mkdir -p "$T/i"
ln -sf $I/shared/driverspecs.h "$T/i/DriverSpecs.h"
ln -sf $I/shared/sdv_driverspecs.h "$T/i/sdv_driverspecs.h"
ln -sf $I/um/ole2.h "$T/i/Ole2.h"
for f in $I/um/*.h $I/shared/*.h; do
    b=$(basename "$f")
    l=${b,,}
    [ "$b" = "$l" ] || ln -sf "$f" "$T/i/$l"
done

compile() { # flags, source, object: adds links for header names in other upper/lower case until it builds
    local out missing file
    for _ in $(seq 40); do
        out=$(clang $1 -fms-extensions -fms-compatibility -fms-compatibility-version=19.30 -w -O2 -fno-builtin -fno-stack-protector \
            -mstack-probe-size=1000000000 -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A00000B \
            -I "$T/i" -I $CRT -I $I/um -I $I/shared -I $I/ucrt -c "$2" -o "$3" 2>&1) && return
        missing=$(sed -n "s/.*fatal error: '\\(.*\\)' file not found.*/\\1/p" <<<"$out" | head -1)
        file=$(find $I -iname "$(basename "$missing")" 2>/dev/null | head -1)
        [ -n "$missing" ] && [ -n "$file" ] || { head -30 <<<"$out"; return 1; }
        ln -sf "$file" "$T/i/$missing"
    done
}

dll_of() {
    case $1 in
    D3D11*) echo d3d11 ;;
    D3DCompile* | D3DReflect*) echo d3dcompiler_47 ;;
    D3D12*) echo d3d12 ;;
    CommandLineToArgv*) echo shell32 ;;
    CreateDXGI*) echo dxgi ;;
    StrTo*) echo shlwapi ;;
    wsprintf* | wvsprintf* | *Window* | *Message* | RegisterClass* | DefWindowProc* | ShowCursor*) echo user32 ;;
    *) echo kernel32 ;;
    esac
}

for name in "$@"; do
    for cpu in arm32 x86; do
        if [ $cpu = arm32 ]; then
            flags="--target=thumbv7-pc-windows-msvc -mcpu=cortex-a15 -D_ARM_ -D_ARM_WINAPI_PARTITION_DESKTOP_SDK_AVAILABLE=1" machine=arm tool=arm
        else
            flags="--target=i686-pc-windows-msvc -D_X86_" machine=x86 tool=i386
        fi
        compile "$flags" $D/$name.c "$T/a.obj"
        compile "$flags" $D/rt32.c "$T/r.obj"
        rm -f "$T"/*.def "$T"/*.lib
        for s in $(llvm-nm -u "$T/a.obj" | awk '{print $2}' | grep -E '^__imp_|^_?(D3D|CreateDXGI)'); do
            s=${s#__imp_}
            [ $cpu = arm32 ] || s=${s#_} # x86 names look like _Name@bytes
            lib=$(dll_of "$s")
            [ -f "$T/$lib.def" ] || printf 'LIBRARY %s.dll\nEXPORTS\n' $lib >"$T/$lib.def"
            echo "$s" >>"$T/$lib.def"
        done
        for def in "$T"/*.def; do llvm-dlltool -k -m $tool -d "$def" -l "${def%.def}.lib"; done
        lld-link /subsystem:console,6.02 /machine:$machine /entry:start /nodefaultlib /safeseh:no /out:$D/$name-$cpu.exe "$T/a.obj" "$T/r.obj" "$T"/*.lib
        ls -l $D/$name-$cpu.exe
    done
done
