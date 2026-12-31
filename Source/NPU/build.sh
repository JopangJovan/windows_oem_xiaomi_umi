#!/bin/bash
# DSP program libumi_npu_skel.so (goes into the firmware folder of the package) and test program npu.exe. Called by ../build.sh npu.
set -eo pipefail
H=/ws/windows_oem_xiaomi_umi/Source/NPU I=/opt/sdk/c/Include/10.0.26100.0 L=/opt/sdk-arm64/c T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
cd $H/skel
bash build.sh >/dev/null
cp libumi_npu_skel.so /ws/soc-port/fw/cdsp/
rm libumi_npu_skel.so
python3 - $T/case.yaml $I/um $I/shared $I/ucrt <<'P'
import json, os, sys
dirs = [{'name': d, 'type': 'directory', 'contents': [{'name': f, 'type': 'file', 'external-contents': os.path.join(d, f)}
         for f in os.listdir(d) if f.lower().endswith(('.h', '.inl'))]} for d in sys.argv[2:]]
json.dump({'version': 0, 'case-sensitive': 'false', 'roots': dirs}, open(sys.argv[1], 'w'))
P
cat > $T/start.c <<'P' # no C start-up code: npu.exe needs only kernel32 and the Universal CRT
#include <stdarg.h>
#include <stddef.h>
int main(void);
void __stdcall ExitProcess(unsigned);
void *__acrt_iob_func(unsigned);
int __stdio_common_vfprintf(unsigned __int64, void *, const char *, void *, va_list);
int printf(const char *f, ...)
{
    va_list a;
    int n;
    va_start(a, f);
    n = __stdio_common_vfprintf(0, __acrt_iob_func(1), f, 0, a);
    va_end(a);
    return n;
}
int _fltused = 1;
void *memset(void *d, int c, size_t n)
{
    unsigned char *p = d;
    while (n--)
        *(volatile unsigned char *)p++ = (unsigned char)c;
    return d;
}
void *memcpy(void *d, const void *s, size_t n)
{
    unsigned char *p = d;
    const unsigned char *q = s;
    while (n--)
        *(volatile unsigned char *)p++ = *q++;
    return d;
}
void start(void) { int r = main(); fflush(0); ExitProcess(r); }
P
F=(--target=aarch64-pc-windows-msvc -fms-extensions -fms-compatibility -fms-compatibility-version=19.30 -w -O2 -fno-stack-protector
   -ivfsoverlay $T/case.yaml -I /opt/wdk/c/Include/10.0.26100.0/km/crt -isystem $I/um -isystem $I/shared -isystem $I/ucrt -D_ARM64_ -DWIN32_LEAN_AND_MEAN)
clang "${F[@]}" -c $H/npu.c -o $T/npu.obj
clang "${F[@]}" -c $T/start.c -o $T/start.obj
lld-link /subsystem:console /machine:arm64 /entry:start /nodefaultlib /out:$H/npu.exe $T/npu.obj $T/start.obj \
    $(find $L -ipath '*arm64*' -iname kernel32.lib | head -1) $(find $L -ipath '*arm64*' -iname ucrt.lib | head -1)
clang "${F[@]}" -c $H/nn.c -o $T/nn.obj
lld-link /subsystem:console /machine:arm64 /entry:start /nodefaultlib /out:$H/nn.exe $T/nn.obj $T/start.obj \
    $(find $L -ipath '*arm64*' -iname kernel32.lib | head -1) $(find $L -ipath '*arm64*' -iname ucrt.lib | head -1)
