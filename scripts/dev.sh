#!/usr/bin/env bash
# Thin Gizlet build/test adapter.
#   ./scripts/dev.sh test      host-side unit tests (no borealis/FFmpeg needed)
#   ./scripts/dev.sh package   build + pack the R36S .gzl into dist/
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

run_test() {
    g++ -std=c++20 -DLEVELUP_HOST_TEST -Iapp/src tests/test_m14_desktop_audio_mixer.cpp \
        app/src/levelup/desktop_audio_mixer.cpp -pthread -o /tmp/t_m14
    /tmp/t_m14
    g++ -std=c++20 -Iapp/src tests/test_m6_audio_jitter.cpp -o /tmp/t_m6
    /tmp/t_m6
    g++ -std=c++20 -DLEVELUP_HOST_TEST -DLEVELUP_TEST_DYNAMIC_GSTREAMER -Iapp/src -pthread tests/test_m13_hw_decoder_policy.cpp \
        app/src/levelup/video_pipeline.cpp app/src/levelup/gst_h264_decoder.cpp \
        app/src/levelup/crypto_util.cpp app/src/levelup/h264_depacketizer.cpp \
        app/src/levelup/h265_depacketizer.cpp -ldl -o /tmp/t_m13
    # The host pipeline start/stop test occasionally deadlocks in CI; rerun once
    # on timeout, while still surfacing assertion failures immediately.
    set +e
    timeout 60 /tmp/t_m13
    local m13_rc=$?
    set -e
    if [ "$m13_rc" -eq 124 ]; then
        echo "test_m13 timed out; retrying once" >&2
        timeout 60 /tmp/t_m13
    elif [ "$m13_rc" -ne 0 ]; then
        exit "$m13_rc"
    fi
    g++ -std=c++20 -DLEVELUP_HOST_TEST -DLEVELUP_NO_CURL -Iapp/src tests/test_m9_updater.cpp \
        app/src/levelup/updater.cpp app/src/levelup/crypto_util.cpp app/src/levelup/store.cpp \
        -lz -lzstd -lpthread -o /tmp/t_m9
    /tmp/t_m9
    g++ -std=c++20 -DLEVELUP_HOST_TEST -DLEVELUP_NO_CURL -Iapp/src tests/test_m5_store_search.cpp \
        app/src/levelup/store.cpp app/src/levelup/crypto_util.cpp -lpthread -o /tmp/t_m5
    /tmp/t_m5
    g++ -std=c++20 -DLEVELUP_HOST_TEST -Iapp/src tests/test_m15_linux_power_supply_guard.cpp \
        app/src/utils/LinuxPowerSupplyGuard.cpp -ldl -Wl,--export-dynamic -o /tmp/t_m15
    /tmp/t_m15
    python3 scripts/patch_borealis_resource_path.py --selftest
    python3 scripts/patch_borealis_r36s_gamepad.py --selftest
}

run_package() {
    local arch
    arch="$(uname -m)"
    if [ "$arch" = "aarch64" ]; then
        cmake -B build-gizlet -G Ninja \
            -DCMAKE_BUILD_TYPE=Release \
            -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
            -DPLATFORM_DESKTOP=ON \
            -DMOONLIGHT_DESKTOP_USE_SYSTEM_PACKAGES=ON \
            -DUSE_GLES3=ON \
            -DUSE_SDL2=ON \
            -DMOONLIGHT_LINUX_REQUIRE_VAAPI=OFF \
            -DLEVELUP_ENABLE_WEBRTC=ON
        cmake --build build-gizlet -j"$(nproc)"
        python3 scripts/package_gizlet.py --version "$VERSION" \
            --binary build-gizlet/LevelUP --build-dir build-gizlet \
            --sysroot / --out-dir dist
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

        cmake -B build-gizlet -G Ninja \
            -DCMAKE_TOOLCHAIN_FILE="$ROOT/scripts/gizlet_arm64_toolchain.cmake" \
            -DCMAKE_BUILD_TYPE=Release \
            -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
            -DPLATFORM_DESKTOP=ON \
            -DMOONLIGHT_DESKTOP_USE_SYSTEM_PACKAGES=ON \
            -DUSE_GLES3=ON \
            -DUSE_SDL2=ON \
            -DMOONLIGHT_LINUX_REQUIRE_VAAPI=OFF \
            -DLEVELUP_ENABLE_WEBRTC=ON
        cmake --build build-gizlet -j"$(nproc)"
        python3 scripts/package_gizlet.py --version "$VERSION" \
            --binary build-gizlet/LevelUP --build-dir build-gizlet \
            --sysroot "$GIZLET_ARM64_SYSROOT" --out-dir dist
    fi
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

case "${1:-package}" in
    test) run_test ;;
    package) run_package ;;
    run) shift; run_app "$@" ;;
    *) echo "usage: $0 [test|package|run]" >&2; exit 2 ;;
esac
