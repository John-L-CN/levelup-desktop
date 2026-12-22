#!/usr/bin/env python3
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SYSROOT = os.environ.get("ARM64_SYSROOT", "/home/niu/arm64-sysroot")
APPDIR = "/tmp/AppDir-arm64"
OUT_DIR = os.path.join(ROOT, "dist-linux-arm64")
OUT_FILE = os.path.join(OUT_DIR, "LevelUP-aarch64.AppImage")
LINUXDEPLOY = os.environ.get("LINUXDEPLOY", "/tmp/linuxdeploy-x86_64.AppImage")
EXTRACTED = "/tmp/linuxdeploy-extracted"

SEARCH_DIRS = [
    os.path.join(SYSROOT, "usr/local/lib"),
    os.path.join(SYSROOT, "usr/lib/aarch64-linux-gnu"),
    os.path.join(SYSROOT, "usr/lib/aarch64-linux-gnu/pulseaudio"),
    os.path.join(SYSROOT, "lib/aarch64-linux-gnu"),
    os.path.join(SYSROOT, "usr/lib"),
]

BLACKLIST_PREFIXES = (
    "ld-linux-aarch64.so",
    "libc.so",
    "libm.so",
    "libdl.so",
    "libpthread.so",
    "librt.so",
    "libresolv.so",
    "libutil.so",
    "libnss_",
    "libstdc++.so",
    "libgcc_s.so",
    "libz.so",
    "libexpat.so",
    "libuuid.so",
    "libX11.so",
    "libX11-xcb.so",
    "libxcb.so",
    "libGL.so",
    "libGLX.so",
    "libGLdispatch.so",
    "libEGL.so",
    "libGLESv",
    "libOpenGL.so",
    "libdrm.so",
    "libdrm_",
    "libgbm.so",
    "libva.so",
    "libva-drm.so",
    "libva-x11.so",
    "libva-wayland.so",
    "libvdpau.so",
    "libvulkan.so",
    "libwayland-egl.so",
    "libasound.so",
    "libwayland-client.so",
    "libfontconfig.so",
    "libfreetype.so",
    "libharfbuzz.so",
    "libfribidi.so",
    "libgmp.so",
    "libgpg-error.so",
    "libp11-kit.so",
    "libthai.so",
    "libcom_err.so",
)


FFMPEG_PREFIXES = (
    "libavcodec.so",
    "libavutil.so",
    "libswresample.so",
    "libavformat.so",
    "libswscale.so",
)

FORBIDDEN_STAGE_PREFIXES = (
    "libva",
    "libvdpau",
    "libGL",
    "libEGL",
    "libGLES",
    "libdrm",
    "libgbm",
    "libvulkan",
)


def is_blacklisted(name: str) -> bool:
    return any(name.startswith(p) for p in BLACKLIST_PREFIXES)


def is_ffmpeg_lib(name: str) -> bool:
    return any(name.startswith(p) for p in FFMPEG_PREFIXES)


def find_lib(name: str):
    for d in SEARCH_DIRS:
        p = os.path.join(d, name)
        if os.path.exists(p):
            return os.path.realpath(p)
    return None


def get_needed(elf_path: str):
    env = os.environ.copy()
    env["LC_ALL"] = "C"
    out = subprocess.check_output(
        ["aarch64-linux-gnu-readelf", "-d", elf_path],
        text=True,
        env=env,
        stderr=subprocess.DEVNULL,
    )
    return re.findall(r"\(NEEDED\)\s+Shared library:\s+\[([^\]]+)\]", out)


def main():
    bin_path = os.path.join(ROOT, "build-linux-arm64/LevelUP")
    if not os.path.exists(bin_path):
        print(f"Missing {bin_path}", file=sys.stderr)
        sys.exit(1)

    if os.path.exists(APPDIR):
        shutil.rmtree(APPDIR)
    os.makedirs(os.path.join(APPDIR, "usr/bin"), exist_ok=True)
    os.makedirs(os.path.join(APPDIR, "usr/lib"), exist_ok=True)
    os.makedirs(os.path.join(APPDIR, "usr/share/LevelUP"), exist_ok=True)
    os.makedirs(os.path.join(APPDIR, "usr/share/applications"), exist_ok=True)
    os.makedirs(os.path.join(APPDIR, "usr/share/icons/hicolor/96x96/apps"), exist_ok=True)

    dst_bin = os.path.join(APPDIR, "usr/bin/LevelUP")
    shutil.copy2(bin_path, dst_bin)
    os.chmod(dst_bin, 0o755)
    subprocess.run(["aarch64-linux-gnu-strip", "--strip-unneeded", dst_bin], check=False)
    patchelf = shutil.which("patchelf")
    if patchelf:
        subprocess.run([patchelf, "--remove-rpath", dst_bin], check=True)

    shutil.copytree(
        os.path.join(ROOT, "resources"),
        os.path.join(APPDIR, "usr/share/LevelUP/resources"),
    )
    shutil.copy2(
        os.path.join(ROOT, "app/platforms/linux/LevelUP.desktop"),
        os.path.join(APPDIR, "usr/share/applications/LevelUP.desktop"),
    )
    shutil.copy2(
        os.path.join(ROOT, "app/platforms/linux/LevelUP.desktop"),
        os.path.join(APPDIR, "LevelUP.desktop"),
    )
    shutil.copy2(
        os.path.join(ROOT, "resources/img/levelup_96.png"),
        os.path.join(APPDIR, "usr/share/icons/hicolor/96x96/apps/LevelUP.png"),
    )
    shutil.copy2(
        os.path.join(ROOT, "resources/img/levelup_96.png"),
        os.path.join(APPDIR, "LevelUP.png"),
    )
    shutil.copy2(
        os.path.join(ROOT, "resources/img/levelup_96.png"),
        os.path.join(APPDIR, ".DirIcon"),
    )
    apprun = os.path.join(APPDIR, "AppRun")
    shutil.copy2(os.path.join(ROOT, "app/platforms/linux/LevelUP.AppRun"), apprun)
    os.chmod(apprun, 0o755)

    seen = set()
    queue = [dst_bin]
    ffmpeg_roots = []
    copied = 0
    while queue:
        cur = queue.pop(0)
        for lib_name in get_needed(cur):
            if lib_name in seen or is_blacklisted(lib_name):
                continue
            seen.add(lib_name)
            real = find_lib(lib_name)
            if not real:
                print(f"WARN: unresolved {lib_name} (needed by {os.path.basename(cur)})")
                continue
            if is_ffmpeg_lib(lib_name):
                ffmpeg_roots.append((lib_name, real))
                continue
            dst_lib = os.path.join(APPDIR, "usr/lib", lib_name)
            shutil.copy2(real, dst_lib)
            os.chmod(dst_lib, 0o755)
            copied += 1
            queue.append(real)
    print(f"Bundled {copied} ARM64 shared libraries into {APPDIR}/usr/lib")

    fallback_dir = os.path.join(APPDIR, "usr/lib/ffmpeg-fallback")
    os.makedirs(fallback_dir, exist_ok=True)
    ffmpeg_seen = set()
    ffmpeg_queue = []
    ffmpeg_copied = 0
    for lib_name, real in ffmpeg_roots:
        if lib_name in ffmpeg_seen:
            continue
        ffmpeg_seen.add(lib_name)
        dst_lib = os.path.join(fallback_dir, lib_name)
        shutil.copy2(real, dst_lib)
        os.chmod(dst_lib, 0o755)
        ffmpeg_copied += 1
        ffmpeg_queue.append(real)
    while ffmpeg_queue:
        cur = ffmpeg_queue.pop(0)
        for lib_name in get_needed(cur):
            if lib_name in seen or lib_name in ffmpeg_seen or is_blacklisted(lib_name):
                continue
            ffmpeg_seen.add(lib_name)
            real = find_lib(lib_name)
            if not real:
                print(f"WARN: unresolved {lib_name} (needed by {os.path.basename(cur)})")
                continue
            dst_lib = os.path.join(fallback_dir, lib_name)
            shutil.copy2(real, dst_lib)
            os.chmod(dst_lib, 0o755)
            ffmpeg_copied += 1
            ffmpeg_queue.append(real)
    print(f"Bundled {ffmpeg_copied} FFmpeg fallback libraries into {fallback_dir}")

    for stage_dir in (os.path.join(APPDIR, "usr/lib"), fallback_dir):
        for entry in os.listdir(stage_dir):
            full = os.path.join(stage_dir, entry)
            if os.path.isdir(full):
                continue
            if any(entry.startswith(p) for p in FORBIDDEN_STAGE_PREFIXES):
                print(f"ERROR: forbidden host graphics/decode library staged: {full}", file=sys.stderr)
                sys.exit(1)
            if stage_dir != fallback_dir and is_ffmpeg_lib(entry):
                print(f"ERROR: FFmpeg library leaked outside fallback dir: {full}", file=sys.stderr)
                sys.exit(1)

    fallback_entries = os.listdir(fallback_dir)
    if not any(f.startswith("libavcodec.so") for f in fallback_entries) or not any(
        f.startswith("libavutil.so") for f in fallback_entries
    ):
        print(f"ERROR: missing libavcodec/libavutil in {fallback_dir}", file=sys.stderr)
        sys.exit(1)

    if not os.path.exists(EXTRACTED):
        subprocess.run([LINUXDEPLOY, "--appimage-extract"], cwd="/tmp", check=True)
        shutil.move("/tmp/squashfs-root", EXTRACTED)

    appimagetool = os.path.join(
        EXTRACTED, "plugins/linuxdeploy-plugin-appimage/usr/bin/appimagetool"
    )
    os.makedirs(OUT_DIR, exist_ok=True)
    if os.path.exists(OUT_FILE):
        os.remove(OUT_FILE)

    env = os.environ.copy()
    env["ARCH"] = "aarch64"
    subprocess.run([appimagetool, APPDIR, OUT_FILE], env=env, check=True)
    print(f"Built {OUT_FILE}")


if __name__ == "__main__":
    main()
