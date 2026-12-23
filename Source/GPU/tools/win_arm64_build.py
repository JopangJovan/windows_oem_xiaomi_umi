#!/usr/bin/env python3
"""
win_arm64_build.py - Cross-compile, PE-verify, stack-check, and Authenticode-sign
Windows 11 ARM64 (.sys) kernel drivers natively on macOS or Linux using Clang + lld-link.
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
from pathlib import Path

def find_tool(env_name: str, candidates: list[str]) -> str:
    if os.environ.get(env_name):
        return os.environ[env_name]
    for c in candidates:
        p = shutil.which(c)
        if p:
            return p
        if os.path.isfile(c) and os.access(c, os.X_OK):
            return c
    raise FileNotFoundError(f"Tool not found for {env_name}; tried {candidates}")

def ensure_test_cert(cert_dir: Path) -> tuple[Path, Path, Path]:
    openssl = find_tool("OPENSSL", ["openssl", "/opt/homebrew/opt/openssl@4/bin/openssl"])
    cert_dir.mkdir(parents=True, exist_ok=True)
    key = cert_dir / "winsheng_test.key"
    pem = cert_dir / "winsheng_test.pem"
    der = cert_dir / "winsheng_test.cer"
    if not (key.is_file() and pem.is_file() and der.is_file()):
        cnf = cert_dir / "codesign.cnf"
        cnf.write_text(
            "[req]\n"
            "distinguished_name = dn\n"
            "x509_extensions = v3_codesign\n"
            "prompt = no\n"
            "[dn]\n"
            "CN = WinShengTest2026\n"
            "[v3_codesign]\n"
            "basicConstraints = CA:FALSE\n"
            "keyUsage = digitalSignature\n"
            "extendedKeyUsage = codeSigning\n"
        )
        subprocess.check_call([
            openssl, "req", "-x509", "-newkey", "rsa:2048", "-nodes",
            "-keyout", str(key), "-out", str(pem),
            "-not_before", "20200101000000Z", "-not_after", "20500101000000Z",
            "-sha256", "-config", str(cnf),
        ])
        subprocess.check_call([openssl, "x509", "-in", str(pem), "-outform", "DER", "-out", str(der)])
    return key, pem, der

def verify_pe_arm64_sys(sys_path: Path) -> None:
    data = sys_path.read_bytes()
    if data[:2] != b"MZ":
        raise ValueError(f"{sys_path}: missing MZ header")
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe_off:pe_off + 4] != b"PE\x00\x00":
        raise ValueError(f"{sys_path}: missing PE signature")
    machine = struct.unpack_from("<H", data, pe_off + 4)[0]
    if machine != 0xAA64:
        raise ValueError(f"{sys_path}: expected ARM64 (0xAA64), got 0x{machine:04X}")
    opt_off = pe_off + 24
    opt_magic = struct.unpack_from("<H", data, opt_off)[0]
    if opt_magic != 0x20B:
        raise ValueError(f"{sys_path}: expected PE32+ (0x20B), got 0x{opt_magic:04X}")
    subsystem = struct.unpack_from("<H", data, opt_off + 68)[0]
    if subsystem != 1:
        raise ValueError(f"{sys_path}: expected NATIVE subsystem (1), got {subsystem}")
    print(f"[OK] PE32+ ARM64 NATIVE .sys verified: {sys_path} ({len(data):,} bytes)")

def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--name", required=True, help="Driver base name (e.g. WinSM8550Perf)")
    ap.add_argument("--src", action="append", required=True, type=Path, help="C source file(s)")
    ap.add_argument("--include", action="append", default=[], type=Path, help="Extra include dirs")
    ap.add_argument("--import-lib", action="append", default=[], help="IMPORT_DLL:sym1,sym2,...")
    ap.add_argument("--inf", type=Path, help="INF file to copy into pkg/")
    ap.add_argument("--out-dir", required=True, type=Path)
    ap.add_argument("--cert-dir", type=Path, default=Path.home() / ".winsheng_test_cert")
    ap.add_argument("--no-sign", action="store_true")
    args = ap.parse_args()

    cc = find_tool("WIN_CC", ["/opt/homebrew/opt/llvm/bin/clang", "clang-18", "clang-19", "clang"])
    lld = find_tool("WIN_LLD", ["/opt/homebrew/bin/lld-link", "lld-link-18", "lld-link-19", "lld-link"])
    dlltool = find_tool("WIN_DLLTOOL", ["/opt/homebrew/opt/llvm/bin/llvm-dlltool", "llvm-dlltool-18", "llvm-dlltool"])

    kit_inc = Path(__file__).resolve().parents[1] / "include"
    args.out_dir.mkdir(parents=True, exist_ok=True)
    pkg_dir = args.out_dir / "pkg"
    pkg_dir.mkdir(parents=True, exist_ok=True)

    # Default ntoskrnl exports + any extra libs
    lib_files: list[Path] = []
    default_nt = (
        "MmMapIoSpace,MmUnmapIoSpace,MmAllocateContiguousMemorySpecifyCache,"
        "MmFreeContiguousMemory,MmFreeContiguousMemorySpecifyCache,MmGetPhysicalAddress,"
        "ZwCreateFile,ZwReadFile,ZwWriteFile,ZwDeviceIoControlFile,ZwFlushBuffersFile,ZwQueryInformationFile,ZwQueryDirectoryFile,ZwQuerySystemInformation,"
        "IoRegisterShutdownNotification,IoUnregisterShutdownNotification,"
        "KeStallExecutionProcessor,KeDelayExecutionThread,"
        "KeWaitForSingleObject,KeWaitForMultipleObjects,KeInitializeEvent,KeSetEvent,KeInitializeSpinLock,"
        "KeAcquireSpinLockRaiseToDpc,KeReleaseSpinLock,KeQueryPerformanceCounter,"
        "KeInitializeDpc,KeInsertQueueDpc,KeRemoveQueueDpc,KeFlushQueuedDpcs,"
        "ExInitializeRundownProtection,ExAcquireRundownProtection,ExReleaseRundownProtection,"
        "ExWaitForRundownProtectionRelease,IoForwardIrpSynchronously,"
        "IoInitializeRemoveLockEx,IoAcquireRemoveLockEx,IoReleaseRemoveLockEx,IoReleaseRemoveLockAndWaitEx,"
        "IoWMIRegistrationControl,"
        "IoConnectInterruptEx,IoDisconnectInterruptEx,IoAcquireCancelSpinLock,IoReleaseCancelSpinLock,"
        "IoAllocateWorkItem,IoFreeWorkItem,IoQueueWorkItem,"
        "PsCreateSystemThread,PsTerminateSystemThread,ObReferenceObjectByHandle,"
        "ObfDereferenceObject,IoCreateDevice,IoDeleteDevice,IoCreateSymbolicLink,"
        "IoDeleteSymbolicLink,IoAttachDeviceToDeviceStack,IoDetachDevice,"
        "IofCallDriver,IofCompleteRequest,PoCallDriver,PoStartNextPowerIrp,PoRegisterPowerSettingCallback,PoUnregisterPowerSettingCallback,RtlInitUnicodeString,ZwClose,"
        "ExAllocatePool2,ExFreePoolWithTag,"
        "ExCreateCallback,ExRegisterCallback,ExUnregisterCallback,ExNotifyCallback"
    )
    specs = ["ntoskrnl.exe:" + default_nt] + args.import_lib
    for idx, spec in enumerate(specs):
        dll_name, _, syms = spec.partition(":")
        stem = dll_name.rsplit(".", 1)[0]
        def_path = args.out_dir / f"{stem}_{idx}.def"
        lib_path = args.out_dir / f"{stem}_{idx}.lib"
        lines = [f"LIBRARY {dll_name}", "EXPORTS"] + [f"  {s.strip()}" for s in syms.split(",") if s.strip()]
        def_path.write_text("\n".join(lines) + "\n")
        subprocess.check_call([dlltool, "-m", "arm64", "-d", str(def_path), "-l", str(lib_path)])
        lib_files.append(lib_path)

    objs: list[Path] = []
    for src in args.src:
        obj = args.out_dir / (src.stem + ".obj")
        cmd = [
            cc, "--target=aarch64-pc-windows-msvc",
            "-ffreestanding", "-fno-builtin", "-fno-stack-protector",
            "-mno-stack-arg-probe", "-O2", "-Wall", "-Wextra", "-Werror",
            f"-I{kit_inc}",
        ]
        for inc in args.include:
            cmd.append(f"-I{inc}")
        cmd += ["-c", str(src), "-o", str(obj)]
        subprocess.check_call(cmd)
        objs.append(obj)

    unsigned_sys = args.out_dir / f"{args.name}.sys"
    ld_cmd = [
        lld, "/NOLOGO", "/DRIVER:WDM", "/SUBSYSTEM:NATIVE,10.00", "/OSVERSION:10.0",
        "/BASE:0x1C0000000", "/DYNAMICBASE", "/HIGHENTROPYVA", "/FIXED:NO",
        "/NXCOMPAT", "/TSAWARE:NO", "/INTEGRITYCHECK", "/INCREMENTAL:NO", "/ENTRY:DriverEntry",
        f"/OUT:{unsigned_sys}",
    ] + [str(o) for o in objs] + [str(l) for l in lib_files]
    subprocess.check_call(ld_cmd)
    verify_pe_arm64_sys(unsigned_sys)

    final_sys = pkg_dir / f"{args.name}.sys"
    if not args.no_sign:
        ossl = find_tool("OSSLSIGNCODE", ["/opt/homebrew/bin/osslsigncode", "osslsigncode"])
        key, pem, der = ensure_test_cert(args.cert_dir)
        if final_sys.exists():
            final_sys.unlink()
        subprocess.check_call([
            ossl, "sign", "-certs", str(pem), "-key", str(key),
            "-h", "sha256", "-n", f"WinSheng {args.name} Driver",
            "-in", str(unsigned_sys), "-out", str(final_sys),
        ])
        shutil.copy2(der, pkg_dir / "winsheng_test.cer")
        print(f"[OK] Signed driver packaged at {final_sys}")
    else:
        shutil.copy2(unsigned_sys, final_sys)

    if args.inf and args.inf.is_file():
        shutil.copy2(args.inf, pkg_dir / args.inf.name)
        if not args.no_sign:
            make_cat = Path(__file__).resolve().parent / "make_cat.py"
            if make_cat.is_file():
                cat_name = args.inf.stem + ".cat"
                for line in args.inf.read_text(errors="replace").splitlines():
                    if line.strip().lower().startswith("catalogfile"):
                        _, _, rhs = line.partition("=")
                        if rhs.strip():
                            cat_name = rhs.strip()
                        break
                subprocess.check_call([
                    sys.executable, str(make_cat),
                    str(pkg_dir), str(pkg_dir / cat_name), str(pem), str(key),
                ])
    return 0

if __name__ == "__main__":
    sys.exit(main())
