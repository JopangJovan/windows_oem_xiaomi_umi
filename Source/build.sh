#!/bin/bash
# Builds signed driver packages (KMDF 1.31). Run inside the umi-woa-dev container with the workspace at /ws:
#   bash /ws/windows_oem_xiaomi_umi/Source/build.sh all            (or: audio battery bluetooth buttons camera flash haptics infrared modem mbb nfc npu sensors touch)
# Result: Source/<Name>/out. ULTRA_TEST=1 adds the ultrasound test commands to the audio driver (never for a release).
# Not built here: the GPU package (QualcommGPU/build), the power driver (SoC/qcpep/build.sh).
set -eo pipefail

SRC=/ws/windows_oem_xiaomi_umi/Source
CERT=/ws/tools/cert/umi-cs
FIRMWARE=/ws/soc-port/fw
WDK=/opt/wdk/c
SHARED=/opt/sdk/c/Include/10.0.26100.0/shared
KM=$WDK/Include/10.0.26100.0/km
LIB=$WDK/Lib/10.0.26100.0/km/ARM64
KMDF_INC=$(find /opt/wdk -type d -path '*wdf/kmdf/1.31' | head -1)
KMDF_LIB=$(find /opt/wdk -type d -ipath '*wdf/kmdf/arm64/1.31' | head -1)
TMP=$(mktemp -d)

CFLAGS=(
    --target=aarch64-pc-windows-msvc -fms-extensions -fms-compatibility -fms-compatibility-version=19.30
    -ffreestanding -O2
    -Wno-everything -Wno-invalid-token-paste
    -Wincompatible-pointer-types -Wimplicit-function-declaration -Wuninitialized
    -DKMDF_VERSION_MAJOR=1 -DKMDF_VERSION_MINOR=31 -DKMDF_MINIMUM_VERSION_REQUIRED=31
    -D_ARM64_ -D_KERNEL_MODE -D__ptr32= -DNTDDI_VERSION=0x0A00000B -D_WIN32_WINNT=0x0A00
    -I "$TMP/inc" -I . -I "$SRC" -I "$KM" -I "$KM/crt" -I "$SHARED" -I "$KMDF_INC"
)
CXXFLAGS=(-fno-exceptions -fno-rtti -fno-threadsafe-statics)
LDFLAGS=(
    /driver /subsystem:native,10.00 /osversion:10.0 /version:10.0 /dynamicbase /nxcompat /tsaware:no
    /machine:arm64 /nodefaultlib
)

# Microsoft's headers include each other with varying upper/lower case. Linux needs a link for every other spelling.
link_headers() {
    mkdir -p "$TMP/inc"
    grep -rhoE '#include *[<"][^>"]+[>"]' "$KMDF_INC" "$KM"/bthxddi.h "$KM"/wdm.h "$KM"/ntddk.h "$SRC"/*/*.[ch] |
        sed -E 's/.*[<"]([^>"]+)[>"]/\1/' | sort -u |
        while read -r name; do
            [ -e "$KM/$name" ] || [ -e "$SHARED/$name" ] || [ -e "$KMDF_INC/$name" ] && continue
            file=$(find "$KMDF_INC" "$KM" "$SHARED" -maxdepth 1 -iname "$name" | head -1)
            [ -z "$file" ] || ln -sf "$file" "$TMP/inc/$name"
        done
    ln -sf "$SHARED/driverspecs.h" "$TMP/inc/DriverSpecs.h"
    ln -sf "$SHARED/sdv_driverspecs.h" "$TMP/inc/sdv_driverspecs.h"
}

sign() { # input, output
    osslsigncode sign -certs $CERT.crt -key $CERT.key -h sha256 -in "$1" -out "$2" >/dev/null
}

# driver FOLDER NAME ENTRY "SOURCES" "LIBRARIES": compiles, links and signs FOLDER/out/NAME.sys
driver() {
    local folder=$1 name=$2 entry=$3 objs=() libs=() src
    cd "$SRC/$folder"
    for src in $4; do
        local obj=$TMP/$name-${src%.*}.obj
        case $src in
        *.cpp) clang++ "${CFLAGS[@]}" "${CXXFLAGS[@]}" -c "$src" -o "$obj" ;;
        *) clang "${CFLAGS[@]}" ${EXTRA:-} -c "$src" -o "$obj" ;;
        esac
        objs+=("$obj")
    done
    [ "$entry" = FxDriverEntry ] && libs=("$KMDF_LIB/wdfdriverentry.lib" "$KMDF_LIB/wdfldr.lib")
    for src in ntoskrnl hal $5 libcntpr ntstrsafe bufferoverflowfastfailk; do libs+=("$LIB/$src.lib"); done
    lld-link "${LDFLAGS[@]}" /entry:"$entry" /out:"$TMP/$name.sys" "${objs[@]}" "${libs[@]}"
    sign "$TMP/$name.sys" "out/$name.sys"
}

# package FOLDER INF HARDWARE_ID [FIRMWARE TARGET]: adds the firmware to the INF and signs a catalog for all files in out/
package() {
    local folder=$1 inf=$2 id=$3 firmware=() files
    cd "$SRC/$folder/out"
    cp "../$inf.inf" .
    [ -z "$4" ] || read -ra firmware <<<"$(python3 "$SRC/add_firmware.py" "$inf.inf" "$FIRMWARE/$4" "$5" | tr '\n' ' ')"
    files=(*.inf)
    for extra in *.sys *.dll *.bin *.tlv *.exe *.dat *.txt; do [ -e "$extra" ] && files+=("$extra"); done
    bash /ws/tools/generate-cat-file/gencat.sh -o "$TMP/$inf.cat" -h "$id" -O _v100_ARM64 -A 2:10.0 \
        "${files[@]}" "${firmware[@]}" >/dev/null
    sign "$TMP/$inf.cat" "$inf.cat"
    echo "== $folder"
    ls -l
}

clean() {
    rm -rf "${SRC:?}/$1/out"
    mkdir -p "$SRC/$1/out"
}

build_audio() {
    clean Audio
    EXTRA="${ULTRA_TEST:+-DUMI_ULTRA_TEST} ${VOICE_TEST:+-DUMI_VOICE_TEST}" driver Audio cs35l41 DriverEntry \
        "umi_adsp.c umi_cs35l41.c umi_mic.c umi_sound.c umi_tune.c umi_voice.c umi_wavert.cpp" "portcls stdunk ksguid" # umi_mic.c includes umi_ultra.c
    cp "$SRC"/../Apps/CallWindow/CallWindow.exe out/
    package Audio cs35l41 'ACPI\UMI0005' audio cs35l41
}

build_battery() {
    clean Battery
    driver Battery qcbattmngr8250 FxDriverEntry umi_battery.c battc
    package Battery qcbattmngr8250 'ACPI\UMI0006'
}

build_bluetooth() {
    clean Bluetooth
    driver Bluetooth qcbtfmuart8250 FxDriverEntry umi_bt.c ""
    cp "$SRC"/../Drivers/Bluetooth/{htbtfw20.tlv,htnv20.bin} "$SRC/Bluetooth/out/"
    package Bluetooth qcbtfmuart8250 'ACPI\UMI0007'
}

build_buttons() {
    clean Buttons
    driver Buttons qcbuttons8250 FxDriverEntry qcbuttons8250.c vhfkm
    package Buttons qcbuttons8250 'ACPI\UMI0004'
}

build_camera() {
    clean Camera
    driver Camera qccamavs8250 DriverEntry "qccamavs8250.c pixels.c" "ks"
    package Camera qccamavs8250 'ACPI\QCOM25A5'
}

build_flash() {
    clean Flash
    driver Flash qccamflash8250 FxDriverEntry qccamflash8250.c ""
    cp "$SRC"/../Apps/Flashlight/Flashlight.exe out/
    package Flash qccamflash8250 'ACPI\QCOM252A'
}
build_infrared() {
    clean Infrared
    driver Infrared irspi FxDriverEntry irspi.c ""
    cp "$SRC"/../Apps/Remote/* out/
    package Infrared irspi 'ACPI\UMI000C'
}

build_haptics() {
    clean Haptics
    driver Haptics qchwnhaptics8250 FxDriverEntry umi_haptics.c "mshwnclxstub vhfkm"
    package Haptics qchwnhaptics8250 'ACPI\UMI000A' haptics qchwnhaptics8250
}

build_modem() {
    local pair
    clean Modem
    EXTRA=${VOICE_TEST:+-DDSP_TRACE=1} driver Modem qcipcmux FxDriverEntry qcipcmux.c wdmsec
    driver Modem qcmdmefs FxDriverEntry qcmdmefs.c wdmsec
    # Qualcomm's pipe driver on two more channel pairs: 20 = IPC router, 10 = file system
    for pair in 20:qcipcpipe 10:qcefspipe; do
        python3 "$SRC/Modem/make_pipe.py" /ws/soc-port/modem-fw/qcqmuxpcie.sys "$TMP/pipe.sys" "${pair%:*}"
        osslsigncode remove-signature -in "$TMP/pipe.sys" -out "$TMP/${pair#*:}.sys" >/dev/null
        sign "$TMP/${pair#*:}.sys" "$SRC/Modem/out/${pair#*:}.sys"
    done
    package Modem qcipcmux '{3a4d657c-0a42-4501-9627-ba1b76ffc39d}\QcQmux_MSFT_AR' \
        modem_pr 'DriverData\Qualcomm\rfs\readonly\firmware\image\modem_pr'
}

build_mbb() { # second package of the folder Modem
    mkdir -p "$SRC/Modem/mbb"
    clean Modem/mbb
    cp "$SRC"/Modem/qcmbbqmi.c "$SRC"/Modem/qcmbbqmi.inf "$SRC/Modem/mbb/"
    driver Modem/mbb qcmbbqmi FxDriverEntry qcmbbqmi.c ""
    package Modem/mbb qcmbbqmi '{7DCB3244-C836-4A0C-A1E9-BD68D385AA2B}\QcMbbNetAdapter_MSFT_AR'
    rm "$SRC"/Modem/mbb/qcmbbqmi.*
}

build_nfc() { # user-mode driver (UMDF 2.31), without the C runtime
    local um=/opt/sdk/c/Include/10.0.26100.0/um umlib=/opt/sdk-arm64/c/um/arm64
    clean NFC
    cd "$SRC/NFC"
    # header names in any upper/lower case, only for this driver
    python3 - "$TMP/case.yaml" /opt/wdk/c/Include/wdf/umdf/2.31 /opt/wdk/c/Include/10.0.26100.0/um/nfc/1.0 "$um" "$SHARED" <<'PY'
import json, os, sys
dirs = [{'name': d, 'type': 'directory', 'contents': [{'name': f, 'type': 'file', 'external-contents': os.path.join(d, f)}
         for f in os.listdir(d) if f.lower().endswith(('.h', '.inl'))]} for d in sys.argv[2:]]
json.dump({'version': 0, 'case-sensitive': 'false', 'roots': dirs}, open(sys.argv[1], 'w'))
PY
    clang -ivfsoverlay "$TMP/case.yaml" --target=aarch64-pc-windows-msvc -fms-extensions -fms-compatibility -fms-compatibility-version=19.30 -O2 \
        -ffreestanding -fno-builtin -fno-stack-protector -Wno-everything -Wincompatible-pointer-types -Wimplicit-function-declaration -Wuninitialized \
        -DUMDF_VERSION_MAJOR=2 -DUMDF_VERSION_MINOR=31 -DUMDF_MINIMUM_VERSION_REQUIRED=31 -DUMDF_DRIVER -D_ARM64_ -DUNICODE \
        -D_UNICODE -DNTDDI_VERSION=0x0A00000B -D_WIN32_WINNT=0x0A00 -DWIN32_LEAN_AND_MEAN \
        -I "$TMP/inc" -I /opt/wdk/c/Include/wdf/umdf/2.31 -I /opt/wdk/c/Include/10.0.26100.0/um/nfc/1.0 \
        -I /opt/wdk/c/Include/10.0.26100.0/um -I "$um" -I "$SHARED" -I "$KM/crt" \
        -c NxpNfcClientDriver.c -o "$TMP/nfc.obj"
    lld-link /dll /machine:arm64 /subsystem:windows,10.00 /nodefaultlib /dynamicbase /nxcompat /entry:DllMain \
        /export:FxDriverEntryUm /out:"$TMP/NxpNfcClientDriver.dll" "$TMP/nfc.obj" \
        /opt/wdk/c/Lib/wdf/umdf/ARM64/2.31/WdfDriverStubUm.lib /opt/wdk/c/Lib/10.0.26100.0/um/ARM64/nfc/1.0/nfccxstub.lib \
        "$umlib/kernel32.Lib" "$umlib/ntdll.lib" "$umlib/OneCoreUAP.Lib"
    sign "$TMP/NxpNfcClientDriver.dll" out/NxpNfcClientDriver.dll
    package NFC NxpNfcClientDriver 'ACPI\UMI000B'
}

build_npu() { # the DSP program (skel/) and the test program npu.exe are built by NPU/build.sh
    clean NPU
    driver NPU qcadsprpc8250 FxDriverEntry "qcadsprpc.c cdsp_rpc.c umi_cdsp.c" wdmsec
    bash "$SRC/NPU/build.sh"
    package NPU qcadsprpc8250 'ACPI\QCOM2560' cdsp qcadsprpc8250
}

build_sensors() {
    clean Sensors
    driver Sensors qcSensors8250 FxDriverEntry \
        "umi_board_sns.c umi_fastrpc.c umi_hid_sns.c umi_qmi_sns.c umi_sensors_main.c umi_slpi.c" vhfkm
    package Sensors qcSensors8250 'ACPI\UMI0009' sensors qcSensors8250
}

build_touch() {
    clean Touch
    driver Touch fts521 FxDriverEntry umi_touch.c vhfkm
    package Touch fts521 'ACPI\UMI0003'
}

ALL="audio battery bluetooth buttons camera flash haptics infrared modem mbb nfc npu sensors touch"
[ $# -gt 0 ] || { sed -n '2,5p' "$0"; exit 1; }
[ "$1" != all ] || set -- $ALL
trap 'rm -rf "$TMP"' EXIT
link_headers
for name in "$@"; do
    [[ " $ALL " == *" $name "* ]] || { echo "unknown package: $name (one of: $ALL)"; exit 1; }
    "build_$name"
done
