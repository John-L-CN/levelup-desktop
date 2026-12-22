#!/usr/bin/env bash
# Build and package the ARM64 Linux AppImage (generic ARM64 Linux handhelds).
# The R36S-specific outputs are built by scripts/dev.sh (ports + gizlet).
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

ARM64_SYSROOT="${ARM64_SYSROOT:-/home/niu/arm64-sysroot}"
ARM64_TOOLCHAIN="${ARM64_TOOLCHAIN:-/home/niu/arm64-toolchain.cmake}"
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
    -DLEVELUP_VERSION="$VERSION" \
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
mv -f "${ROOT_DIR}/dist-linux-arm64/LevelUP-aarch64.AppImage" \
    "${ROOT_DIR}/dist-linux-arm64/LevelUP-Handheld-ARM64-v${VERSION}.AppImage"
echo "Built dist-linux-arm64/LevelUP-Handheld-ARM64-v${VERSION}.AppImage"
