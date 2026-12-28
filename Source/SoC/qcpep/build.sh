#!/usr/bin/env bash
# Builds QualcommPEP (SM8250 port from woa-pipa) with clang + WDK 26100, KMDF 1.31, WPP stubbed.
# Run inside umi-woa-dev:latest with the workspace mounted at /workspace and refs at /refs.
set -e
SRC=/tmp/qpep; rm -rf $SRC; cp -r /refs/woa-pipa/drivers/qualcommpep/QualcommPEP $SRC; cd $SRC
python3 /work/umi_patches.py $SRC
B=/tmp/qpep_obj; rm -rf $B; mkdir -p $B /tmp/inc
KM=/opt/wdk/c/Include/10.0.26100.0/km; SH=/opt/sdk/c/Include/10.0.26100.0/shared; LIB=/opt/wdk/c/Lib/10.0.26100.0/km/ARM64; WDF=/opt/wdk/c/Lib/wdf/kmdf/ARM64/1.31
ln -sf $SH/driverspecs.h /tmp/inc/DriverSpecs.h; ln -sf $SH/sdv_driverspecs.h /tmp/inc/sdv_driverspecs.h
# case-fix symlinks: any #include name whose exact case is missing but a case-insensitive match exists
python3 - "$SRC" $KM /opt/wdk/c/Include/10.0.26100.0/shared $SH /opt/wdk/c/Include/wdf/kmdf/1.31 <<'PY'
import os,re,sys
dirs=sys.argv[2:]; idx={}
for d in dirs:
    for f in os.listdir(d): idx.setdefault(f.lower(),os.path.join(d,f))
names=set()
for root in [sys.argv[1]]+dirs:
    for r,_,fs in os.walk(root):
        for f in fs:
            if f.lower().endswith(('.h','.c','.inc')):
                try: names|=set(re.findall(r'#\s*include\s*[<"]([^>"/\\]+)[>"]',open(os.path.join(r,f),errors='ignore').read()))
                except: pass
n=0
for nm in names:
    if any(os.path.exists(os.path.join(d,nm)) for d in dirs): continue
    t=idx.get(nm.lower())
    if t and not os.path.exists('/tmp/inc/'+nm): os.symlink(t,'/tmp/inc/'+nm); n+=1
print('case-fix links:',n)
PY
# empty .tmh files for every include
grep -rhoE '#include "[A-Za-z0-9_]+\.tmh"' . | sed -E 's/.*"(.*)"/\1/' | sort -u | while read t; do echo "#include <evntrace.h>" > /tmp/inc/$t; done
INC=$(grep -o '<AdditionalIncludeDirectories>[^<]*' qcpep8250/QcPep8250.vcxproj | head -1 | sed 's/<AdditionalIncludeDirectories>//' | tr ';' '\n' | grep '^\.\.' | sed 's|\\|/|g; s|^\.\./|-I '$SRC'/|' | tr '\n' ' ')
export CF="--target=aarch64-pc-windows-msvc -fms-extensions -fms-compatibility -fms-compatibility-version=19.30 -ffreestanding -O2 -fno-strict-aliasing
 -Wno-invalid-token-paste -Wno-pragma-pack -Wno-nonportable-include-path -Wno-deprecated-declarations -Wno-visibility -Wno-microsoft-anon-tag
 -Wno-ignored-attributes -Wno-ignored-pragma-intrinsic -Wno-microsoft-enum-forward-reference -Wno-unknown-pragmas -Wno-void-pointer-to-int-cast
 -Wno-int-to-void-pointer-cast -Wno-unused-value -Wno-microsoft-cast -Wno-incompatible-pointer-types-discards-qualifiers
 -DKMDF_VERSION_MAJOR=1 -DKMDF_VERSION_MINOR=31 -DKMDF_MINIMUM_VERSION_REQUIRED=31 -DPEP_TARGET_8250=1 -DPOOL_NX_OPTIN=1 -DPOOL_ZERO_DOWN_LEVEL_SUPPORT=1
 -D_ARM64_ -DARM64 -D_KERNEL_MODE -D__ptr32= -DNTDDI_VERSION=0x0A00000B -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00
 ${UMI_PLOG:+-DUMI_PLOG} -include /work/wpp_stub.h -I /tmp/inc $INC -I $KM -I $KM/crt -I /opt/wdk/c/Include/10.0.26100.0/shared -I $SH -I /opt/wdk/c/Include/wdf/kmdf/1.31"
grep -o 'ClCompile Include="[^"]*' qcpep8250/QcPep8250.vcxproj | cut -d'"' -f2 | sed 's|\\|/|g; s|^\.\./||' > /tmp/srcs.txt
echo "sources: $(wc -l < /tmp/srcs.txt)"
cat /tmp/srcs.txt | xargs -P 8 -I{} sh -c 'o=/tmp/qpep_obj/$(echo {} | tr / _ ).obj; clang $CF -c '$SRC'/{} -o $o 2>/tmp/qpep_obj/$(echo {} | tr / _).err || echo "FAIL {}"'
if [ -n "$UMI_PLOG" ]; then clang $CF -DUMI_PLOG -c /work/plog.c -o $B/zz_plog.obj 2>&1 | grep -E "error|warning: impl" || true; fi
nf=$(ls $B/*.err | xargs -n1 sh -c 'grep -q "error:" $0 && echo $0' | wc -l); echo "files with errors: $nf"
if [ "$nf" != 0 ]; then ls $B/*.err | xargs -n1 sh -c 'grep -q "error:" $0 && echo $0' | head -5 | while read e; do echo "== $e"; grep -m5 'error:' $e; done; exit 1; fi
lld-link /driver /subsystem:native,10.00 /osversion:10.0 /version:10.0 /dynamicbase /nxcompat /tsaware:no /machine:arm64 /entry:FxDriverEntry /nodefaultlib \
  /out:/tmp/qcpep.unsigned.sys $B/*.obj $WDF/wdfdriverentry.lib $WDF/wdfldr.lib $LIB/ntoskrnl.lib $LIB/hal.lib $LIB/libcntpr.lib $LIB/bufferoverflowfastfailk.lib $LIB/ntstrsafe.lib $LIB/wdmsec.lib $LIB/cng.lib $LIB/ksecdd.lib $LIB/wmilib.lib 2>&1 | head -40
rm -f /tmp/qcpep.signed.sys
osslsigncode sign -certs /ws/tools/cert/umi-cs.crt -key /ws/tools/cert/umi-cs.key -h sha256 -in /tmp/qcpep.unsigned.sys -out /tmp/qcpep.signed.sys >/dev/null
mkdir -p /work/out && cp -f /tmp/qcpep.signed.sys /work/out/qcpep${UMI_PLOG:+-plog}.sys && ls -l /work/out/
