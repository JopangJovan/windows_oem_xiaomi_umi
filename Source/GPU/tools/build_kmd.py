#!/usr/bin/env python3
"""Cross-compile Adreno650-WoA KMD (.sys) for Windows 11 ARM64 using Clang + lld-link + WDK."""
from __future__ import annotations

import json
import os
import shutil
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WS = Path("/workspace")
KMD = ROOT / "kmd"
SRC = KMD / "src"
OUT = ROOT / "build" / "kmd"
PKG = ROOT / "build" / "pkg"
FW_DIR = WS / "gpu-port" / "firmware"
CERT_CRT = WS / "tools" / "cert" / "umi-dev.crt"
CERT_KEY = WS / "tools" / "cert" / "umi-dev.key"
CERT_CER = WS / "tools" / "cert" / "umi-dev.cer"

WDK_INC = Path(os.environ.get("WDK_INC", "/opt/wdk/c/Include/10.0.26100.0"))
SDK_INC = Path(os.environ.get("SDK_INC", "/opt/sdk/c/Include/10.0.26100.0"))
WDK_LIB = Path(os.environ.get("WDK_LIB", "/opt/wdk/c/Lib/10.0.26100.0/km/ARM64"))
CC = os.environ.get("WIN_CC", "clang")
LLD = os.environ.get("WIN_LLD", "lld-link")

SOURCES = [
    "ddi.c",
    "hw.c",
    "disp.c",
    "disp_mpo.c",
    "dp.c",
    "eng.c",
    "msm.c",
    "a740_sched.c",
    "log.c",
    "smc_arm64.S",
]


def make_vfs_overlay(out_dir: Path) -> Path:
    overlay = out_dir / "wdk_vfs.json"
    entries = []
    for base in (WDK_INC, SDK_INC):
        for sub in ("km", "km/crt", "shared", "um"):
            d = base / sub
            if d.is_dir():
                for p in d.rglob("*"):
                    if p.is_file():
                        entries.append({
                            "type": "file",
                            "name": str(p),
                            "external-contents": str(p),
                        })
    overlay.write_text(json.dumps({"version": 0, "case-sensitive": False, "roots": entries}))
    return overlay


def verify_sys(path: Path) -> None:
    data = path.read_bytes()
    assert data[:2] == b"MZ", "Missing MZ"
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    assert data[pe_off:pe_off + 4] == b"PE\x00\x00", "Missing PE"
    machine = struct.unpack_from("<H", data, pe_off + 4)[0]
    assert machine == 0xAA64, f"Expected ARM64 0xAA64, got 0x{machine:04x}"
    print(f"[OK] Built ARM64 WDDM KMD: {path} ({len(data):,} bytes)")


def main() -> int:
    OUT.mkdir(parents=True, exist_ok=True)
    overlay = make_vfs_overlay(OUT)

    cflags = [
        "--target=aarch64-pc-windows-msvc",
        "-ffreestanding",
        "-fno-stack-protector",
        "-mno-stack-arg-probe",
        "-O2",
        "-D_KERNEL_MODE",
        "-D_ARM64_",
        "-DARM64",
        "-DWINNT",
        "-D_WIN32_WINNT=0x0A00",
        "-DNTDDI_VERSION=0x0A000010",
        "-DPOOL_ZERO_DOWN_LEVEL_SUPPORT=1",
        "-fms-extensions",
        "-fms-compatibility",
        "-D__ptr32=",
        "-D__ptr64=",
        f"-I{KMD}",
        f"-I{SRC}",
        "-isystem", str(WDK_INC / "km"),
        "-isystem", str(WDK_INC / "km/crt"),
        "-isystem", str(WDK_INC / "shared"),
        "-isystem", str(SDK_INC / "shared"),
        "-isystem", str(SDK_INC / "um"),
        "-ivfsoverlay", str(overlay),
        "-Wno-nonportable-include-path",
        "-Wno-pragma-pack",
        "-Wno-ignored-attributes",
        "-Wno-microsoft-anon-tag",
        "-Wno-unused-function",
    ]

    objs = []
    for f in SOURCES:
        src_path = SRC / f
        obj_path = OUT / (Path(f).stem + ".obj")
        if f.endswith(".S"):
            cmd = [CC, "--target=aarch64-pc-windows-msvc", "-c", str(src_path), "-o", str(obj_path)]
        else:
            cmd = [CC, *cflags, "-c", str(src_path), "-o", str(obj_path)]
        print(f"[CC] {f}")
        subprocess.run(cmd, check=True)
        objs.append(str(obj_path))

    out_sys = OUT / "Adreno650.sys"
    link_cmd = [
        LLD,
        "/driver",
        "/subsystem:native,10.00",
        "/entry:DriverEntry",
        "/machine:arm64",
        "/nodefaultlib",
        "/tsaware:no",
        "/merge:.impcall=.rdata",
        "/merge:.00cfg=.rdata",
        f"/out:{out_sys}",
        *objs,
        str(WDK_LIB / "ntoskrnl.lib"),
        str(WDK_LIB / "hal.lib"),
        str(WDK_LIB / "displib.lib"),
        str(WDK_LIB / "libcntpr.lib"),
        str(WDK_LIB / "bufferoverflowfastfailk.lib"),
    ]
    print(f"[LD] {out_sys.name}")
    subprocess.run(link_cmd, check=True)
    verify_sys(out_sys)

    # Package + Authenticode sign + generate Adreno650.cat
    if PKG.exists():
        shutil.rmtree(PKG)
    PKG.mkdir(parents=True)

    signed_sys = PKG / "Adreno650.sys"
    subprocess.run([
        "osslsigncode", "sign",
        "-certs", str(CERT_CRT),
        "-key", str(CERT_KEY),
        "-h", "sha256",
        "-in", str(out_sys),
        "-out", str(signed_sys),
    ], check=True)

    shutil.copy2(KMD / "Adreno650.inf", PKG / "Adreno650.inf")
    shutil.copy2(FW_DIR / "a650_gmu.bin", PKG / "a650_gmu.bin")
    shutil.copy2(FW_DIR / "a650_sqe.fw", PKG / "a650_sqe.fw")
    shutil.copy2(FW_DIR / "a650_zap.elf", PKG / "a650_zap.mbn")

    # Bundle & sign ARM64 Mesa Turnip Vulkan 1.4 ICD + DXVK D3D11 UMD + VKD3D D3D12 UMD
    d3d11_dll = ROOT / "build" / "d3d11" / "dist" / "adreno740_d3d11umd.dll"
    d3d12_dll = ROOT.parent / "src" / "sharky-release" / "extracted" / "adreno740_d3d12umd.dll"
    vk_dll = ROOT / "build" / "mesa-turnip" / "src" / "freedreno" / "vulkan" / "vulkan_freedreno.dll"
    for src_dll in (d3d11_dll, d3d12_dll, vk_dll):
        if src_dll.is_file():
            unsigned_tmp = OUT / (src_dll.name + ".unsigned")
            res = subprocess.run([
                "osslsigncode", "remove-signature",
                "-in", str(src_dll),
                "-out", str(unsigned_tmp),
            ], capture_output=True)
            in_file = unsigned_tmp if (res.returncode == 0 and unsigned_tmp.is_file()) else src_dll
            subprocess.run([
                "osslsigncode", "sign",
                "-certs", str(CERT_CRT),
                "-key", str(CERT_KEY),
                "-h", "sha256",
                "-in", str(in_file),
                "-out", str(PKG / src_dll.name),
            ], check=True)
    (PKG / "freedreno_icd.aarch64.json").write_text(json.dumps({
        "file_format_version": "1.0.0",
        "ICD": {
            "library_path": ".\\vulkan_freedreno.dll",
            "api_version": "1.4.311"
        }
    }, indent=2) + "\n")

    cat_signed = PKG / "Adreno650.cat"
    subprocess.run([
        "python3", str(ROOT / "tools" / "make_cat.py"),
        str(PKG),
        str(cat_signed),
        str(CERT_CRT),
        str(CERT_KEY),
    ], check=True)

    shutil.copy2(CERT_CER, PKG / "umi-dev.cer")
    (PKG / "install-adreno650.bat").write_text(
        "@echo off\r\n"
        "certutil -addstore -f Root \"%~dp0umi-dev.cer\"\r\n"
        "certutil -addstore -f TrustedPublisher \"%~dp0umi-dev.cer\"\r\n"
        "pnputil /add-driver \"%~dp0Adreno650.inf\" /install\r\n"
        "echo Done. Reboot Windows.\r\n"
        "pause\r\n"
    )
    print(f"[OK] Built signed Adreno650 KMD package in {PKG}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
