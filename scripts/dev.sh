#!/usr/bin/env bash
# LevelUP Linux handheld shell build adapter (Ports + Gizlet OS).
#   ./scripts/dev.sh test      shared host-side tests + handheld patch selftests
#   ./scripts/dev.sh package   build + pack the Gizlet OS .gzl into dist/
#   ./scripts/dev.sh ports     build + pack the Ports (dArkOS/ArkOS) .zip into dist-ports/
#   ./scripts/dev.sh all       package + ports from a single build
#   ./scripts/dev.sh run       run a local build
# On x86_64 the native aarch64-linux-gnu cross toolchain is used (no QEMU
# emulation); on a native aarch64 host the system packages are used directly.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

VERSION="$(python3 - <<'PY'
import re
text = open('gizlet.toml', encoding='utf-8').read()
m = re.search(r'^version\s*=\s*"([^"]+)"', text, re.M)
print(m.group(1) if m else '')
PY
)"
if [ -z "$VERSION" ]; then
    echo "cannot read version from gizlet.toml" >&2
    exit 1
fi

SYSROOT_FOR_PACKAGE=""

run_test() {
    bash scripts/host-tests.sh
    python3 scripts/patch_borealis_r36s_gamepad.py --selftest
}

build_arm64() {
    local arch
    arch="$(uname -m)"
    if [ "$arch" = "aarch64" ]; then
        SYSROOT_FOR_PACKAGE="/"
        cmake -B build-gizlet -G Ninja \
            -DCMAKE_BUILD_TYPE=Release \
            -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
            -DLEVELUP_VERSION="$VERSION" \
            -DPLATFORM_DESKTOP=ON \
            -DMOONLIGHT_DESKTOP_USE_SYSTEM_PACKAGES=ON \
            -DUSE_GLES3=ON \
            -DUSE_SDL2=ON \
            -DMOONLIGHT_LINUX_REQUIRE_VAAPI=OFF \
            -DLEVELUP_ENABLE_WEBRTC=ON
    else
        : "${GIZLET_ARM64_SYSROOT:?set GIZLET_ARM64_SYSROOT to the extracted Ubuntu 24.04 ARM64 sysroot}"
        if [ -z "${GIZLET_ARM64_DEPS_PREFIX:-}" ]; then
            if [ -n "${CMAKE_PREFIX_PATH:-}" ]; then
                GIZLET_ARM64_DEPS_PREFIX="${CMAKE_PREFIX_PATH%%:*}"
            else
                GIZLET_ARM64_DEPS_PREFIX="${HOME}/levelup-r36s-deps"
            fi
        fi
        export GIZLET_ARM64_SYSROOT GIZLET_ARM64_DEPS_PREFIX
        export CC=aarch64-linux-gnu-gcc
        export CXX=aarch64-linux-gnu-g++
        export AR=aarch64-linux-gnu-ar
        export LD=aarch64-linux-gnu-ld
        export STRIP=aarch64-linux-gnu-strip
        export CMAKE_PREFIX_PATH="${GIZLET_ARM64_DEPS_PREFIX}${CMAKE_PREFIX_PATH:+:${CMAKE_PREFIX_PATH}}"
        SYSROOT_FOR_PACKAGE="$GIZLET_ARM64_SYSROOT"

        cmake -B build-gizlet -G Ninja \
            -DCMAKE_TOOLCHAIN_FILE="$ROOT/scripts/gizlet_arm64_toolchain.cmake" \
            -DCMAKE_BUILD_TYPE=Release \
            -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
            -DLEVELUP_VERSION="$VERSION" \
            -DPLATFORM_DESKTOP=ON \
            -DMOONLIGHT_DESKTOP_USE_SYSTEM_PACKAGES=ON \
            -DUSE_GLES3=ON \
            -DUSE_SDL2=ON \
            -DMOONLIGHT_LINUX_REQUIRE_VAAPI=OFF \
            -DLEVELUP_ENABLE_WEBRTC=ON
    fi
    cmake --build build-gizlet -j"$(nproc)"
}

package_gizlet() {
    python3 scripts/package_gizlet.py --version "$VERSION" \
        --binary build-gizlet/LevelUP --build-dir build-gizlet \
        --sysroot "$SYSROOT_FOR_PACKAGE" --out-dir dist
}

package_ports() {
    python3 scripts/package_ports.py --version "$VERSION" \
        --binary build-gizlet/LevelUP --build-dir build-gizlet \
        --sysroot "$SYSROOT_FOR_PACKAGE" --out-dir dist-ports
}

run_app() {
    export LEVELUP_RESOURCE_DIR="$ROOT/resources"
    if [ -x build-gizlet/LevelUP ]; then
        (cd build-gizlet && ./LevelUP "$@")
    elif [ -x build-linux-arm64/LevelUP ]; then
        (cd build-linux-arm64 && ./LevelUP "$@")
    elif [ -x dist-win64/LevelUP.exe ]; then
        LEVELUP_WINDOW_SIZE="${LEVELUP_WINDOW_SIZE:-1024x768}" ./dist-win64/LevelUP.exe "$@"
    else
        echo "no runnable LevelUP build found; run '$0 package' first" >&2
        exit 1
    fi
}

case "${1:-all}" in
    test) run_test ;;
    package) build_arm64; package_gizlet ;;
    ports) build_arm64; package_ports ;;
    all) build_arm64; package_gizlet; package_ports ;;
    run) shift; run_app "$@" ;;
    *) echo "usage: $0 [test|package|ports|all|run]" >&2; exit 2 ;;
esac
