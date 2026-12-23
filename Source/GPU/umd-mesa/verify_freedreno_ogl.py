#!/usr/bin/env python3
"""Verify a dispatcher or unstripped native WGL ICD with LLVM's COFF tools before packaging."""
import argparse
import json
from pathlib import Path
import re
import subprocess

# Mesa 3b45ed48, src/gallium/targets/wgl/gallium_wgl.def.in
REQUIRED = set("""
DrvCopyContext DrvCreateContext DrvCreateLayerContext DrvDeleteContext
DrvDescribeLayerPlane DrvDescribePixelFormat DrvGetLayerPaletteEntries
DrvGetProcAddress DrvPresentBuffers DrvRealizeLayerPalette DrvReleaseContext
DrvSetCallbackProcs DrvSetContext DrvSetLayerPaletteEntries DrvSetPixelFormat
DrvShareLists DrvSwapBuffers DrvSwapLayerBuffers DrvValidateVersion
""".split())
FORBIDDEN = {
    "vulkan-1.dll", "vulkan_freedreno.dll", "vulkan_freedreno_x86.dll",
    "adreno740_ogl.dll", "adreno740_ogl_x86.dll", "libglapi.dll",
    "libglapi_x86.dll", "libwinpthread-1.dll", "libc++.dll", "libstdc++-6.dll",
    "d3d11.dll", "dxgi.dll", "adreno740_d3d11umd.dll", "adreno740_d3d11umd_x86.dll",
}


def inspect(dll, *command):
    return subprocess.check_output([*command, str(dll)], text=True, errors="replace")


def verify(dll, arch, database=None, dispatcher=False):
    errors = []

    def require(condition, message):
        if not condition:
            errors.append(message)

    data = dll.read_bytes()
    stem = "adreno740_ogl" if dispatcher else "adreno740_ogl_freedreno"
    expected = stem + ("_x86" if arch == "x86" else "") + ".dll"
    require(dll.name == expected, f"expected file {expected}")
    headers = inspect(dll, "llvm-readobj", "--file-headers")
    require("IMAGE_FILE_DLL" in headers, "missing PE DLL characteristic")
    if arch == "x86":
        require("IMAGE_FILE_MACHINE_I386" in headers and "Magic: 0x10B" in headers,
                "expected i386 PE32")
    else:
        require(re.search(r"\bIMAGE_FILE_MACHINE_ARM64X?\b", headers) and "Magic: 0x20B" in headers,
                "expected ARM64 PE32+")
        config = inspect(dll, "llvm-readobj", "--coff-load-config")

        def nonzero(field):
            match = re.search(rf"\b{field}:\s*(0x[0-9a-fA-F]+|[0-9]+)", config)
            return match and int(match[1], 0) != 0

        require(nonzero("CHPEMetadataPointer"), "missing CHPE metadata")
        require(nonzero("DynamicValueRelocTable") or
                (nonzero("DynamicValueRelocTableSection") and nonzero("DynamicValueRelocTableOffset")),
                "missing hybrid relocations")
        for kind in ("ARM64", "ARM64EC"):
            require(re.search(rf"0x[\da-fA-F]+\s*-\s*0x[\da-fA-F]+\s+{kind}\b", config),
                    f"missing {kind} code range")

    exports = inspect(dll, "llvm-readobj", "--coff-exports")
    names = set(re.findall(r"^\s*Name:\s*(\S+)\s*$", exports, re.M))
    missing = REQUIRED - names
    require(not missing, f"missing ICD exports {sorted(missing)}")
    require(not any(re.fullmatch(r"_?Drv\w+@\d+", name) for name in names),
            "decorated ICD export")
    imports = inspect(dll, "llvm-readobj", "--coff-imports")
    deps = {name.lower() for name in re.findall(r"Name:\s*(\S+\.dll)", imports, re.I)}
    require(deps, "no PE imports found")
    require(not deps & FORBIDDEN, f"forbidden imports {sorted(deps & FORBIDDEN)}")

    tables = inspect(dll, "llvm-objdump", "-p")
    export_name = re.search(r"Export Table:.*?DLL name:\s*(\S+)", tables, re.S)
    require(export_name and export_name[1] == expected, "wrong PE export-directory DLL name")
    # Restrict the search to the version block. The DLL may also contain
    # unrelated strings with the same keys in its read-only data.
    version_start = data.find("VS_VERSION_INFO\0".encode("utf-16-le")) - 6
    require(version_start >= 0, "missing VERSIONINFO")
    length = int.from_bytes(data[version_start:version_start + 2], "little")
    version = data[version_start:version_start + length]
    for field in ("InternalName", "OriginalFilename"):
        key = (field + "\0").encode("utf-16-le")
        start = version.find(key)
        value = (start + len(key) + 3) & ~3  # DWORD-aligned VERSIONINFO string
        require(start >= 0 and version.startswith((expected + "\0").encode("utf-16-le"), value),
                f"wrong VERSIONINFO {field}")
    if dispatcher:
        views = exports.split("HybridObject {")
        require(len(views) == (1 if arch == "x86" else 2), "wrong number of PE views")
        for view in views:
            entries = re.findall(r"^\s*Name:\s*(\S+)\s*$", view, re.M)
            require(len(entries) == len(REQUIRED) and set(entries) == REQUIRED,
                    "expected exactly 19 undecorated ICD exports in each PE view")
            require(not re.search(r"RVA:\s*0x0+\b", view), "null ICD export")
        require(deps == {"kernel32.dll", "advapi32.dll"}, f"unexpected imports {sorted(deps)}")
        if arch == "arm64x":
            asm = inspect(dll, "llvm-objdump", "-d", "--triple=aarch64-windows", "--no-show-raw-insn")
            require(re.search(r"\bret\b", asm), "no ARM64 disassembly")
            require(not re.search(r"^\s*[\da-f]+:\s+(?:mrs|msr|dc|ic|tlbi|sys|sysl|hvc|smc|eret)\b",
                                  asm, re.I | re.M),
                    "unexpected system register or cache instruction in the dispatcher")
    else:
        for marker in (b"wddm://adreno740", b"A740D11SetWsiShell"):
            require(marker in data, f"missing marker {marker!r}")

        symbols = inspect(dll, "llvm-nm", "--defined-only", "--just-symbol-name")
        functions = {s.lstrip("_#") for s in symbols.splitlines()}
        for name in ("fd_screen_create", "msm_submit_sp_new", "ir3_compile_shader_nir",
                     "fd_wddm_export_scanout"):
            require(name in functions, f"missing native symbol {name}")
        for name in ("zink_create_screen", "tu_CreateInstance", "tu_CreateDevice"):
            require(name not in symbols, f"unexpected renderer symbol {name}")

        if database:
            units = json.loads(database.read_text(encoding="utf-8"))
            shims = [unit for unit in units if Path(unit["file"]).name == "fd_wddm.c"]
            require(len(shims) == 1, f"expected one WDDM compilation unit, found {len(shims)}")
    if errors:
        raise SystemExit(f"FAIL {dll.name}\n  " + "\n  ".join(errors))
    print(f"PASS {dll.name}, {arch}, {len(data)} bytes, {len(REQUIRED)} ICD exports")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dll", type=Path)
    parser.add_argument("arch", choices=("arm64x", "x86"))
    parser.add_argument("--compile-commands", type=Path, help="native Meson compile_commands.json")
    parser.add_argument("--dispatcher", action="store_true")
    args = parser.parse_args()
    try:
        verify(args.dll, args.arch, args.compile_commands, args.dispatcher)
    except (OSError, subprocess.CalledProcessError, ValueError, KeyError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
