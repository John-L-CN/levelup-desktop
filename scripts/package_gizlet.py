#!/usr/bin/env python3
"""Build a Gizlet OS .gzl package for LevelUP (R36S / RK3326, arm64).

The package entry is a small static ELF launcher. It invokes Gizlet Runtime 1's
loader directly with --library-path "<app>/lib:<app>/lib/ffmpeg-fallback:<runtime>/lib",
so the app's bundled libraries are actually searched (gizlet-run's own
--library-path would otherwise hide them).

Usage:
    python3 scripts/package_gizlet.py --version 0.5.0 \
        --binary build-linux-arm64/LevelUP \
        --out-dir dist-gizlet
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
APP_ID = "io.github.levelup.levelup"
TARGET = "aarch64-unknown-linux-gnu"
TIER = "lite"

# Libraries supplied by Gizlet Runtime 1 (glibc, C++ runtime, Mesa/EGL/GLES,
# DRM/GBM, ALSA, udev) or impossible to mix with it. Everything else the final
# binary needs, including FFmpeg's transitive dependencies, is bundled.
BLACKLIST_PREFIXES = (
    "ld-linux-aarch64.so",
    "libc.so",
    "libm.so",
    "libdl.so",
    "libpthread.so",
    "librt.so",
    "libresolv.so",
    "libutil.so",
    "libanl.so",
    "libnss_",
    "libstdc++.so",
    "libgcc_s.so",
    "libatomic.so",
    "libGL.so",
    "libGLX",
    "libGLdispatch",
    "libEGL",
    "libGLES",
    "libOpenGL",
    "libgbm.so",
    "libdrm",
    "libvulkan",
    "libgallium",
    "libglapi",
    "libasound.so",
    "libudev.so",
    "libwayland-client.so",
    "libwayland-server.so",
)

# GStreamer core and the GLib family are dlopen'ed from Runtime 1 at runtime;
# do not bundle them (or the libraries glib/gio resolve through). Mixing an
# older Ubuntu glib/gio/pcre2 with Runtime 1's GStreamer produced
# "libpcre2-8.so.0: no version information available" and prevented the
# v4l2slh264dec plugins from loading consistently.
DONT_BUNDLE_IF_PRESENT = (
    "libgstreamer-1.0",
    "libgst",
    "libgobject-2.0",
    "libglib-2.0",
    "libgio-2.0",
    "libgmodule-2.0",
    "libgthread-2.0",
    "libpcre2-",
    "libffi.so",
    "libmount.so",
    "libselinux.so",
    "libblkid.so",
)


def run(cmd: list[str], **kwargs) -> subprocess.CompletedProcess:
    kwargs.setdefault("check", True)
    return subprocess.run(cmd, text=True, **kwargs)


def first_tool(*names: str) -> str:
    for name in names:
        if shutil.which(name):
            return name
    raise RuntimeError("none of these tools were found: " + ", ".join(names))


def host_is_aarch64() -> bool:
    import platform

    return platform.machine().lower() in ("aarch64", "arm64")


READELF = first_tool("aarch64-linux-gnu-readelf", "readelf")
STRIP = first_tool("aarch64-linux-gnu-strip", "strip")
CC = first_tool("aarch64-linux-gnu-gcc", "gcc")


def is_blacklisted(name: str) -> bool:
    return any(name.startswith(prefix) for prefix in BLACKLIST_PREFIXES)


def needed_libs(elf: Path) -> list[str]:
    # readelf localises its output ("共享库：[...]") under non-C locales; the
    # packaging regex is English, so force the C locale.
    env = os.environ.copy()
    env["LC_ALL"] = "C"
    out = run(
        [READELF, "-d", str(elf)],
        stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
        env=env,
    ).stdout
    return re.findall(r"\(NEEDED\)\s+Shared library:\s+\[([^\]]+)\]", out)


def find_lib(name: str, search_dirs: list[Path]) -> Path | None:
    for directory in search_dirs:
        candidate = directory / name
        if candidate.exists():
            return candidate.resolve()
    return None


def dependency_library_dirs() -> list[Path]:
    """Explicit dependency prefixes used by the Gizlet ARM64 build.

    CMake finds imported libraries such as libdatachannel through
    CMAKE_PREFIX_PATH, so the packager must search those same prefixes.
    LD_LIBRARY_PATH entries are already library directories.
    """
    dirs: list[Path] = []
    for raw in os.environ.get("CMAKE_PREFIX_PATH", "").split(os.pathsep):
        if raw:
            prefix = Path(raw)
            dirs.extend((prefix / "lib", prefix / "lib64"))
    for raw in os.environ.get("LD_LIBRARY_PATH", "").split(os.pathsep):
        if raw:
            dirs.append(Path(raw))
    return dirs


def bundle_libraries(binary: Path, lib_dir: Path, sysroot: Path, build_dir: Path) -> int:
    search_dirs = [
        *dependency_library_dirs(),
        sysroot / "usr/local/lib",
        sysroot / "usr/lib/aarch64-linux-gnu",
        sysroot / "usr/lib/aarch64-linux-gnu/pulseaudio",
        sysroot / "lib/aarch64-linux-gnu",
        sysroot / "usr/lib",
        build_dir,
        build_dir / "lib",
    ]
    lib_dir.mkdir(parents=True, exist_ok=True)
    seen: set[str] = set()
    queue = [binary.resolve()]
    copied = 0
    unresolved: list[str] = []
    while queue:
        current = queue.pop(0)
        for lib_name in needed_libs(current):
            if lib_name in seen or is_blacklisted(lib_name):
                continue
            if any(lib_name.startswith(prefix) for prefix in DONT_BUNDLE_IF_PRESENT):
                continue
            seen.add(lib_name)
            real = find_lib(lib_name, search_dirs)
            if real is None:
                unresolved.append(f"{lib_name} (needed by {current.name})")
                continue
            dest = lib_dir / lib_name
            shutil.copy2(real, dest)
            os.chmod(dest, 0o755)
            copied += 1
            queue.append(real)
    if unresolved:
        raise RuntimeError("Unresolved ARM64 libraries:\n  " + "\n  ".join(sorted(set(unresolved))))
    return copied


def make_manifest(version: str) -> dict:
    return {
        "schema": 1,
        "id": APP_ID,
        "name": "LevelUP",
        "names": {"zh-CN": "LevelUP 云游戏", "en": "LevelUP"},
        "version": version,
        "description": "Cloud gaming on your handheld: log in, pick a game and stream it over Wi-Fi.",
        "descriptions": {
            "zh-CN": "掌机上的云游戏客户端：登录、选游戏、一键开流，把大作串到 R36S 上玩。",
            "en": "Cloud gaming on your handheld: log in, pick a game and stream it over Wi-Fi.",
        },
        "category": "app",
        "color": "#1f2937",
        "runtime": 1,
        "target": TARGET,
        "tier": TIER,
        "entry": "bin/launcher",
        "icon": "icon.png",
    }


def write_checksums(stage: Path) -> None:
    lines: list[str] = []
    for path in sorted(p for p in stage.rglob("*") if p.is_file() and p.name != "CHECKSUMS"):
        rel = path.relative_to(stage).as_posix()
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        lines.append(f"{digest}  {rel}\n")
    (stage / "CHECKSUMS").write_text("".join(lines), encoding="utf-8", newline="\n")


def zip_package(stage: Path, out_file: Path) -> None:
    out_file.parent.mkdir(parents=True, exist_ok=True)
    if out_file.exists():
        out_file.unlink()
    with zipfile.ZipFile(out_file, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9, allowZip64=False) as zf:
        for path in sorted(p for p in stage.rglob("*") if p.is_file()):
            rel = path.relative_to(stage).as_posix()
            info = zipfile.ZipInfo(rel, date_time=(2024, 1, 1, 0, 0, 0))
            info.create_system = 3
            mode = path.stat().st_mode & 0o777
            info.external_attr = (stat.S_IFREG | mode) << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            info.flag_bits |= 0x800  # UTF-8 names (all paths here are ASCII)
            zf.writestr(info, path.read_bytes(), compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--version", required=True, help="version without leading v, e.g. 0.5.0")
    parser.add_argument("--binary", type=Path, default=ROOT / "build-linux-arm64" / "LevelUP")
    parser.add_argument("--out-dir", type=Path, default=ROOT / "dist-gizlet")
    parser.add_argument("--sysroot", type=Path, default=Path(os.environ.get("ARM64_SYSROOT", "/" if host_is_aarch64() else "/home/niu/arm64-sysroot")))
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build-linux-arm64")
    parser.add_argument("--icon", type=Path, default=ROOT / "store" / "icon.png")
    args = parser.parse_args()

    version = args.version.lstrip("v")
    if not re.fullmatch(r"\d+\.\d+\.\d+(?:-[0-9A-Za-z.-]+)?", version):
        raise SystemExit(f"invalid version: {version}")
    binary = args.binary.resolve()
    if not binary.is_file():
        raise SystemExit(f"missing ARM64 binary: {binary}")
    icon = args.icon if args.icon.is_file() else ROOT / "resources" / "img" / "levelup_icon.jpg"
    if not icon.is_file():
        raise SystemExit("store icon not found")

    stage = Path(tempfile.mkdtemp(prefix="levelup-gzl-"))
    try:
        (stage / "bin").mkdir(parents=True)
        shutil.copy2(binary, stage / "bin" / "levelup")
        os.chmod(stage / "bin" / "levelup", 0o755)
        if shutil.which(STRIP):
            try:
                run([STRIP, "--strip-unneeded", str(stage / "bin" / "levelup")])
            except subprocess.CalledProcessError:
                pass

        launcher_src = ROOT / "tools" / "gizlet-launcher" / "launcher.c"
        run(
            [
                CC,
                f"--sysroot={args.sysroot}",
                "-static",
                "-O2",
                "-s",
                "-Wall",
                "-Wextra",
                str(launcher_src),
                "-o",
                str(stage / "bin" / "launcher"),
            ]
        )
        os.chmod(stage / "bin" / "launcher", 0o755)

        copied = bundle_libraries(stage / "bin" / "levelup", stage / "lib", args.sysroot, args.build_dir)
        shutil.copytree(ROOT / "resources", stage / "resources")
        if icon.suffix.lower() == ".png":
            shutil.copy2(icon, stage / "icon.png")
        else:
            # The store wants a square raster icon; package/manifest paths can
            # point at the same source. Convert with Pillow when available.
            try:
                from PIL import Image

                image = Image.open(icon).convert("RGB").resize((512, 512), Image.LANCZOS)
                image.save(stage / "icon.png")
            except Exception as exc:
                raise SystemExit(f"icon must be PNG or Pillow-convertible: {exc}") from exc

        manifest = make_manifest(version)
        (stage / "manifest.json").write_text(
            json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n"
        )
        write_checksums(stage)

        out_name = f"{APP_ID}-{version}-{TARGET}-{TIER}.gzl"
        out_file = args.out_dir / out_name
        zip_package(stage, out_file)
        digest = hashlib.sha256(out_file.read_bytes()).hexdigest()
        size = out_file.stat().st_size
        print(f"packaged {out_file.name}: {size:,} bytes, sha256={digest}, libs={copied}")
        return 0
    finally:
        shutil.rmtree(stage, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
