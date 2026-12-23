#!/usr/bin/env python3
"""Apply native WGL changes to a copy of the common Mesa 27 overlay.

After applying apply_turnip_27.py and the WDK include adjustments, copy
/tmp/mesa27 to /tmp/mesa27-fd before Meson setup. Use the same ICD basename
here and in -Dgallium-wgl-dll-name. Never reapply the common overlay here.
"""
import argparse
from pathlib import Path
import subprocess

BASE = Path(__file__).resolve().parent
PATCH = BASE / "freedreno-native-ogl27.patch"
WGL = Path("src/gallium/targets/wgl")
PIN = "3b45ed48e81f5237e66199add1d4aaa25150e270"
NAMES = ("adreno740_ogl_freedreno", "adreno740_ogl_freedreno_x86")


def replace_once(text, old, new):
    if text.count(new) == 1:
        return text
    if text.count(old) != 1 or new in text:
        raise SystemExit(f"Missing or ambiguous Meson anchor {old!r}")
    return text.replace(old, new, 1)


def apply_patch(root):
    def run(*args):
        return subprocess.run(
            ["git", "apply", *args, str(PATCH)], cwd=root,
            capture_output=True, text=True,
        )

    check = run("--check", "--whitespace=error")
    if check.returncode:
        if run("--reverse", "--check").returncode:
            raise SystemExit(check.stderr)
        return
    result = run("--whitespace=error")
    if result.returncode:
        raise SystemExit(result.stderr)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("name", choices=NAMES)
    args = parser.parse_args()
    root = args.root.resolve()
    if root != Path("/tmp").resolve() / "mesa27-fd":
        parser.error("Native changes require the separate /tmp/mesa27-fd copy")
    if not (root / "src/freedreno/drm/wddm/fd_wddm.c").is_file():
        parser.error("Missing common WDDM overlay")
    if (root / ".git").exists():
        head = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=root, text=True)
        if head.strip() != PIN:
            parser.error(f"Expected Mesa {PIN}")

    target = root / WGL / "meson.build"
    frontend = root / "src/gallium/frontends/wgl/meson.build"
    meson = target.read_text(encoding="utf-8")
    if "wgl_sources = ['wgl.c']" not in meson or meson.count("input : 'adreno740_ogl.rc'") != 1:
        parser.error("Apply apply_turnip_27.py to the common tree before copying it")

    meson = replace_once(meson, "wgl_sources = ['wgl.c']", """wgl_sources = ['wgl.c']
if not with_gallium_freedreno or with_gallium_zink or with_freedreno_vk
  error('Use -Dgallium-drivers=freedreno -Dvulkan-drivers= for the native copy')
endif
wgl_sources += files('freedreno_dxgi_framebuffer.cpp')""")
    meson = replace_once(
        meson,
        "_wgl_windres = find_program('aarch64-w64-mingw32-windres', "
        "'i686-w64-mingw32-windres', 'llvm-windres', 'windres', required : false)",
        "_wgl_windres = find_program('windres', required : true)",
    )
    meson = replace_once(
        meson, "driver_d3d12, driver_zink, winsys_d3d12_wgl",
        """driver_d3d12, driver_zink, driver_freedreno, winsys_d3d12_wgl,
    cc.find_library('gdi32'),
    cc.find_library('user32'),
    cc.find_library('ole32'),""",
    )
    deps = "_wgl_deps = [idep_xmlconfig, driver_zink, idep_mesautilformat]"
    front = replace_once(frontend.read_text(encoding="utf-8"), deps,
                         deps + "\n_wgl_deps += [driver_freedreno]")

    source = BASE / "overlay" / WGL
    rc = (source / "adreno740_ogl_freedreno.rc.in").read_text(encoding="utf-8")
    if rc.count("@ICD_FILENAME@") != 2:
        parser.error("Expected two filename fields in the native resource template")
    outputs = {
        target: meson,
        frontend: front,
        target.parent / "adreno740_ogl.rc": rc.replace("@ICD_FILENAME@", args.name + ".dll"),
    }
    for name in ("a740_wsi_shell.h", "freedreno_dxgi_framebuffer.cpp"):
        outputs[target.parent / name] = (source / name).read_text(encoding="utf-8")

    # Check all inputs before touching the copy. Refuse symlinks into the
    # production tree and replace generated files without following hardlinks.
    if any(path.resolve() != path for path in outputs):
        parser.error("Expected ordinary files inside the native source copy")
    apply_patch(root)
    for path, content in outputs.items():
        data = content.encode("utf-8")
        if not path.exists() or path.read_bytes() != data:
            path.unlink(missing_ok=True)
            path.write_bytes(data)
    print(f"Applied native WGL overlay for {args.name}.dll in {root}")


if __name__ == "__main__":
    main()
