#!/bin/bash
# Signs new catalogs for the phone packages (unmodified binaries of Qualcomm, Microsoft and the WOA project) in place.
# Run inside the umi-woa-dev container with the workspace at /ws: bash sign_packages.sh FOLDER INF HARDWARE_ID [...]
set -eo pipefail
CERT=/ws/tools/cert/umi-cs
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
while [ $# -ge 3 ]; do
    cd "/ws/windows_oem_xiaomi_umi/Drivers/$1"
    cat=$(iconv -f utf-16 -t utf-8 "$2" 2>/dev/null | grep -aq CatalogFile && iconv -f utf-16 -t utf-8 "$2" || cat "$2")
    cat=$(tr -d '\r' <<<"$cat" | grep -aiE '^ *CatalogFile' | grep -iE 'arm64|CatalogFile *=' | tail -1 | sed 's/.*= *//; s/ *;.*//; s/ *$//')
    rm -f ./*.cat
    mapfile -t files < <(find . -type f | sed 's,^\./,,' | sort)
    bash /ws/tools/generate-cat-file/gencat.sh -o "$TMP/o.cat" -h "$3" -O _v100_ARM64 -A 2:10.0 "${files[@]}" >/dev/null
    osslsigncode sign -certs $CERT.crt -key $CERT.key -h sha256 -in "$TMP/o.cat" -out "$cat" >/dev/null
    rm -f "$TMP/o.cat"
    echo "$1: $cat (${#files[@]} files)"
    shift 3
done
