#!/usr/bin/env python3
"""Build and verify the standalone WGL dispatcher with LLVM-MinGW on PATH."""
import argparse
from pathlib import Path
import subprocess
import tempfile

from verify_freedreno_ogl import verify

SOURCE = Path(__file__).resolve().parent / "overlay/src/gallium/targets/wgl"


def build(arch, output):
    x86 = arch == "x86"
    prefix = ("i686" if x86 else "aarch64") + "-w64-mingw32-"
    dll = output / ("adreno740_ogl_x86.dll" if x86 else "adreno740_ogl.dll")
    flags = (["-Wl,--kill-at,--enable-stdcall-fixup,--entry,_DispatchEntry@12"]
             if x86 else ["-marm64x", "-Wl,--entry,DispatchEntry"])
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output) as tmp:
        rc = Path(tmp) / "dispatcher.rc"
        res = rc.with_suffix(".res")
        template = (SOURCE / "adreno740_ogl_dispatch.rc.in").read_text(encoding="utf-8")
        rc.write_text(template.replace("@ICD_FILENAME@", dll.name), encoding="utf-8")
        subprocess.run([prefix + "windres", "-O", "res", "-i", rc, "-o", res], check=True)
        candidate = Path(tmp) / dll.name
        subprocess.run([
            prefix + "clang", *flags, "-std=c11", "-Oz", "-Wall", "-Wextra", "-Wpedantic", "-Werror",
            "-Wframe-larger-than=2047", "-shared", "-nostdlib", "-s", "-Wl,--gc-sections",
            SOURCE / "adreno740_ogl_dispatch.c", SOURCE / "adreno740_ogl_dispatch.def",
            res, "-ladvapi32", "-lkernel32", "-lmingw32", "-lmingwex", "-o", candidate,
        ], check=True)
        verify(candidate, arch, dispatcher=True)
        candidate.replace(dll)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("arch", choices=("arm64x", "x86", "both"))
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    for target in (("arm64x", "x86") if args.arch == "both" else (args.arch,)):
        build(target, args.output)
