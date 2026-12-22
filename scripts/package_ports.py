#!/usr/bin/env python3
"""Build a Ports (dArkOS / ArkOS) zip for LevelUP on R36S (RK3326, arm64).

Layout of the produced zip:
    LevelUP.sh                  launcher (run from the ports directory)
    levelup/bin/levelup         main binary (same ARM64 build as the Gizlet package)
    levelup/lib/*.so*           recursively bundled non-system libraries
    levelup/resources/          fonts, i18n, icons, game library

Usage:
    python3 scripts/package_ports.py --version 0.5.6 \
        --binary build-gizlet/LevelUP --build-dir build-gizlet \
        --sysroot "$GIZLET_ARM64_SYSROOT" --out-dir dist-ports
"""

from __future__ import annotations

import argparse
import hashlib
import importlib.util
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

# Reuse the dependency discovery helpers from package_gizlet.py so both packages
# bundle the same set of libraries.
_spec = importlib.util.spec_from_file_location("package_gizlet", Path(__file__).with_name("package_gizlet.py"))
gz = importlib.util.module_from_spec(_spec)
assert _spec.loader is not None
_spec.loader.exec_module(gz)


def bundle_libraries(binary: Path, lib_dir: Path, sysroot: Path, build_dir: Path) -> int:
    """Bundle every non-system NEEDED library (incl. glib/gio for dArkOS)."""
    search_dirs = [
        *gz.dependency_library_dirs(),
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
        for lib_name in gz.needed_libs(current):
            if lib_name in seen or gz.is_blacklisted(lib_name):
                continue
            seen.add(lib_name)
            real = gz.find_lib(lib_name, search_dirs)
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


def write_launcher(stage: Path, version: str) -> None:
    template = (ROOT / "ports" / "LevelUP.sh").read_text(encoding="utf-8")
    launcher = stage / "LevelUP.sh"
    launcher.write_text(template.replace("@VERSION@", version), encoding="utf-8", newline="\n")
    os.chmod(launcher, 0o755)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--version", required=True, help="version without leading v, e.g. 0.5.6")
    parser.add_argument("--binary", type=Path, default=ROOT / "build-gizlet" / "LevelUP")
    parser.add_argument("--out-dir", type=Path, default=ROOT / "dist-ports")
    parser.add_argument("--sysroot", type=Path, default=Path(os.environ.get("GIZLET_ARM64_SYSROOT", "/")))
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build-gizlet")
    args = parser.parse_args()

    version = args.version.lstrip("v")
    if not re.fullmatch(r"\d+\.\d+\.\d+(?:-[0-9A-Za-z.-]+)?", version):
        raise SystemExit(f"invalid version: {version}")
    binary = args.binary.resolve()
    if not binary.is_file():
        raise SystemExit(f"missing ARM64 binary: {binary}")

    stage = Path(tempfile.mkdtemp(prefix="levelup-ports-"))
    try:
        app = stage / "levelup"
        (app / "bin").mkdir(parents=True)
        shutil.copy2(binary, app / "bin" / "levelup")
        os.chmod(app / "bin" / "levelup", 0o755)
        if shutil.which(gz.STRIP):
            try:
                gz.run([gz.STRIP, "--strip-unneeded", str(app / "bin" / "levelup")])
            except subprocess.CalledProcessError:
                pass

        copied = bundle_libraries(app / "bin" / "levelup", app / "lib", args.sysroot, args.build_dir)
        shutil.copytree(ROOT / "resources", app / "resources")
        write_launcher(stage, version)

        args.out_dir.mkdir(parents=True, exist_ok=True)
        out_file = args.out_dir / f"LevelUP-Ports-R36S-v{version}.zip"
        gz.zip_package(stage, out_file)
        digest = hashlib.sha256(out_file.read_bytes()).hexdigest()
        print(f"packaged {out_file.name}: {out_file.stat().st_size:,} bytes, sha256={digest}, libs={copied}")
        return 0
    finally:
        shutil.rmtree(stage, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
