#!/usr/bin/env bash
# Cross-compile and package all 3 desktop targets on Ubuntu:
#   1. Linux x86_64 AppImage  -> dist-linux-x64/LevelUP-x86_64.AppImage
#   2. Linux ARM64 AppImage   -> dist-linux-arm64/LevelUP-aarch64.AppImage
#   3. Windows x64 bundle     -> dist-win64/LevelUP.exe (+ DLLs + resources)
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

ARM64_SYSROOT="${ARM64_SYSROOT:-/home/niu/arm64-sysroot}"
ARM64_TOOLCHAIN="${ARM64_TOOLCHAIN:-/home/niu/arm64-toolchain.cmake}"
WIN64_SYSROOT="${WIN64_SYSROOT:-/home/niu/win64-sysroot}"
WIN64_TOOLCHAIN="${WIN64_TOOLCHAIN:-/home/niu/win64-toolchain.cmake}"
LINUXDEPLOY="${LINUXDEPLOY:-/tmp/linuxdeploy-x86_64.AppImage}"

TARGETS="${1:-all}"

build_linux_x64() {
    echo "=== [1/3] Building Linux x86_64 ==="
    cmake -B build-linux-x64 -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
        -DPLATFORM_DESKTOP=ON \
        -DMOONLIGHT_DESKTOP_USE_SYSTEM_PACKAGES=ON \
        -DUSE_GLES3=ON \
        -DUSE_SDL2=ON \
        -DLEVELUP_ENABLE_WEBRTC=ON
    cmake --build build-linux-x64

    cp resources/img/levelup_96.png /tmp/LevelUP.png
    rm -rf /tmp/AppDir-x64
    mkdir -p /tmp/AppDir-x64/usr/bin /tmp/AppDir-x64/usr/share/LevelUP
    cp build-linux-x64/LevelUP /tmp/AppDir-x64/usr/bin/LevelUP
    chmod +x /tmp/AppDir-x64/usr/bin/LevelUP
    cp -r resources /tmp/AppDir-x64/usr/share/LevelUP/
    chmod +x app/platforms/linux/LevelUP.AppRun
    mkdir -p dist-linux-x64
    rm -f dist-linux-x64/LevelUP-x86_64.AppImage
    (
        cd dist-linux-x64
        APPIMAGE_EXTRACT_AND_RUN=1 ARCH=x86_64 NO_STRIP=1 "$LINUXDEPLOY" \
            --appdir /tmp/AppDir-x64 \
            --desktop-file ../app/platforms/linux/LevelUP.desktop \
            --icon-file /tmp/LevelUP.png \
            --custom-apprun ../app/platforms/linux/LevelUP.AppRun \
            --exclude-library "libGL.so*" \
            --exclude-library "libEGL.so*" \
            --exclude-library "libGLES*.so*" \
            --exclude-library "libGLX*.so*" \
            --exclude-library "libOpenGL.so*" \
            --exclude-library "libgbm.so*" \
            --exclude-library "libdrm*.so*" \
            --exclude-library "libva*.so*" \
            --exclude-library "libvdpau.so*" \
            --output appimage
    )
    for forbidden_lib in 'libGL.so*' 'libEGL.so*' 'libGLES*.so*' 'libGLX*.so*' \
        'libOpenGL.so*' 'libgbm.so*' 'libdrm*.so*' 'libva*.so*' 'libvdpau.so*'; do
        if find /tmp/AppDir-x64/usr/lib -name "$forbidden_lib" -print -quit | grep -q .; then
            echo "ERROR: Host graphics/decode library was bundled unexpectedly in x64 AppDir: $forbidden_lib" >&2
            rm -f dist-linux-x64/LevelUP-x86_64.AppImage
            exit 1
        fi
    done
}

build_linux_arm64() {
    echo "=== [2/3] Cross-compiling Linux ARM64 ==="
    if [ ! -e "${ARM64_SYSROOT}/lib" ] && [ -d "${ARM64_SYSROOT}/usr/lib" ]; then
        ln -s usr/lib "${ARM64_SYSROOT}/lib"
    fi
    PKG_CONFIG_DIR="" \
    PKG_CONFIG_LIBDIR="${ARM64_SYSROOT}/usr/lib/aarch64-linux-gnu/pkgconfig:${ARM64_SYSROOT}/usr/share/pkgconfig:${ARM64_SYSROOT}/usr/local/lib/pkgconfig" \
    PKG_CONFIG_SYSROOT_DIR="${ARM64_SYSROOT}" \
    cmake -B build-linux-arm64 -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="${ARM64_TOOLCHAIN}" \
        -DCMAKE_PREFIX_PATH="${ARM64_SYSROOT}/usr/local" \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
        -DPLATFORM_DESKTOP=ON \
        -DMOONLIGHT_DESKTOP_USE_SYSTEM_PACKAGES=ON \
        -DUSE_GLES3=ON \
        -DUSE_SDL2=ON \
        -DMOONLIGHT_LINUX_REQUIRE_VAAPI=OFF \
        -DLEVELUP_ENABLE_WEBRTC=ON \
        -DCMAKE_EXE_LINKER_FLAGS="-L${ARM64_SYSROOT}/usr/lib/aarch64-linux-gnu -Wl,-rpath-link,${ARM64_SYSROOT}/usr/lib/aarch64-linux-gnu" \
        -DCMAKE_SHARED_LINKER_FLAGS="-L${ARM64_SYSROOT}/usr/lib/aarch64-linux-gnu -Wl,-rpath-link,${ARM64_SYSROOT}/usr/lib/aarch64-linux-gnu"
    rm -f build-linux-arm64/LevelUP
    cmake --build build-linux-arm64
    if aarch64-linux-gnu-objdump -T build-linux-arm64/LevelUP | grep -Eq 'GLIBC_2\.(4[0-9]|[5-9][0-9])'; then
        echo "ERROR: build-linux-arm64/LevelUP linked against host GLIBC > 2.39!" >&2
        aarch64-linux-gnu-objdump -T build-linux-arm64/LevelUP | grep -E 'GLIBC_2\.(4[0-9]|[5-9][0-9])' >&2
        exit 1
    fi
    python3 "${ROOT_DIR}/scripts/package_arm64_appimage.py"
}

build_win64() {
    echo "=== [3/3] Cross-compiling Windows x64 ==="
    PKG_CONFIG_DIR="" \
    PKG_CONFIG_LIBDIR="${WIN64_SYSROOT}/ucrt64/lib/pkgconfig:${WIN64_SYSROOT}/ucrt64/share/pkgconfig" \
    PKG_CONFIG_SYSROOT_DIR="${WIN64_SYSROOT}" \
    cmake -B build-win64 -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="${WIN64_TOOLCHAIN}" \
        -DCMAKE_PREFIX_PATH="${WIN64_SYSROOT}/ucrt64" \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
        -DPLATFORM_DESKTOP=ON \
        -DMOONLIGHT_DESKTOP_USE_SYSTEM_PACKAGES=ON \
        -DUSE_D3D11=ON \
        -DLEVELUP_ENABLE_WEBRTC=ON \
        -DCMAKE_C_FLAGS="-isystem /home/niu/win64-compat-inc" \
        -DCMAKE_CXX_FLAGS="-isystem /home/niu/win64-compat-inc" \
        -DCMAKE_EXE_LINKER_FLAGS="-static-libgcc -static-libstdc++ -Wl,-Bstatic,-lwinpthread,-Bdynamic"
    cmake --build build-win64
    python3 "${ROOT_DIR}/scripts/package_win64.py"
}

case "$TARGETS" in
    all)
        build_linux_x64
        build_linux_arm64
        build_win64
        ;;
    linux-x64)
        build_linux_x64
        ;;
    linux-arm64)
        build_linux_arm64
        ;;
    win64)
        build_win64
        ;;
    *)
        echo "Usage: $0 [all|linux-x64|linux-arm64|win64]" >&2
        exit 1
        ;;
esac

echo "=== Done ==="
ls -lh dist-linux-x64/LevelUP-x86_64.AppImage dist-linux-arm64/LevelUP-aarch64.AppImage dist-win64/LevelUP.exe 2>/dev/null || true
