#!/usr/bin/env bash
set -euo pipefail

# Native local Switch 1 NRO build (runs directly inside C:\devkitPro\msys2, no Docker/WSL/NAS).
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-build/switch}"
LEVELUP_ENABLE_WEBRTC="${LEVELUP_ENABLE_WEBRTC:-1}"
LEVELUP_SWITCH_DEPS_PREFIX="${LEVELUP_SWITCH_DEPS_PREFIX:-${REPO_ROOT}/build/deps/switch}"
LEVELUP_SWITCH_FFMPEG_PREFIX="${LEVELUP_SWITCH_FFMPEG_PREFIX:-${REPO_ROOT}/build/deps/switch-ffmpeg-min}"

export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
export DEVKITA64="${DEVKITA64:-${DEVKITPRO}/devkitA64}"
export PATH="${DEVKITPRO}/tools/bin:${DEVKITA64}/bin:${PATH}"

cd "${REPO_ROOT}"

CMAKE_WEBRTC_FLAGS="-DLEVELUP_ENABLE_WEBRTC=OFF"
NRO_NAME="Moonlight.nro"
if [[ "${LEVELUP_ENABLE_WEBRTC}" == "1" ]]; then
    NRO_NAME="LevelUp-NX.nro"
    if [[ ! -f "${LEVELUP_SWITCH_DEPS_PREFIX}/lib/libdatachannel.a" ]]; then
        echo ">>> Missing libdatachannel.a at ${LEVELUP_SWITCH_DEPS_PREFIX}/lib; running build_switch1_local_deps.sh"
        bash "${SCRIPT_DIR}/build_switch1_local_deps.sh"
    fi
    CMAKE_WEBRTC_FLAGS="-DLEVELUP_ENABLE_WEBRTC=ON -DLEVELUP_SWITCH_DEPS_PREFIX=${LEVELUP_SWITCH_DEPS_PREFIX} -DLEVELUP_SWITCH_FFMPEG_PREFIX=${LEVELUP_SWITCH_FFMPEG_PREFIX}"
fi

NJOBS="$(nproc)"
echo ">>> Native local cross-compiling Switch 1 ${NRO_NAME} in ${BUILD_DIR} (-j${NJOBS})"
if [[ -f "${BUILD_DIR}/build.ninja" ]]; then
    rm -f "${BUILD_DIR}/CMakeCache.txt" "${BUILD_DIR}/build.ninja" "${BUILD_DIR}/rules.ninja"
fi
# MSYS2 GNU Make rejects Windows drive colons (E:/...) emitted by gcc -MD in compiler_depend.make.
find "${BUILD_DIR}" -name "compiler_depend.make" -delete 2>/dev/null || true
NEED_RECONFIGURE=0
if [[ ! -f "${BUILD_DIR}/Makefile" ]] || \
   ! grep -q "CMAKE_DEPENDS_USE_COMPILER:BOOL=FALSE" "${BUILD_DIR}/CMakeCache.txt" 2>/dev/null || \
   grep -q "ENABLE_UPSCALING:BOOL=ON" "${BUILD_DIR}/CMakeCache.txt" 2>/dev/null; then
    NEED_RECONFIGURE=1
fi
if [[ "${LEVELUP_ENABLE_WEBRTC}" == "1" ]] && \
   [[ -f "${LEVELUP_SWITCH_FFMPEG_PREFIX}/lib/libavcodec.a" ]] && \
   [[ -f "${LEVELUP_SWITCH_FFMPEG_PREFIX}/lib/libavutil.a" ]] && \
   [[ -f "${BUILD_DIR}/CMakeFiles/Moonlight.dir/link.txt" ]] && \
   grep -qE "lib/switch/libavcodec\.a|-ldav1d" "${BUILD_DIR}/CMakeFiles/Moonlight.dir/link.txt" 2>/dev/null; then
    echo ">>> Detected minimal FFmpeg at ${LEVELUP_SWITCH_FFMPEG_PREFIX}; reconfiguring CMake"
    NEED_RECONFIGURE=1
fi
if [[ "${NEED_RECONFIGURE}" == "1" ]]; then
    cmake -G "Unix Makefiles" -B "${BUILD_DIR}" -DCMAKE_BUILD_TYPE=Release -DCMAKE_DEPENDS_USE_COMPILER=FALSE -DPLATFORM_SWITCH=ON -DUSE_DEKO3D=ON -DENABLE_UPSCALING=OFF ${CMAKE_WEBRTC_FLAGS} || true
    cmake -G "Unix Makefiles" -B "${BUILD_DIR}" -DCMAKE_BUILD_TYPE=Release -DCMAKE_DEPENDS_USE_COMPILER=FALSE -DPLATFORM_SWITCH=ON -DUSE_DEKO3D=ON -DENABLE_UPSCALING=OFF ${CMAKE_WEBRTC_FLAGS}
fi
make -C "${BUILD_DIR}" "${NRO_NAME}" -j"${NJOBS}"

NRO_PATH="${REPO_ROOT}/${BUILD_DIR}/${NRO_NAME}"
if [[ ! -f "${NRO_PATH}" ]]; then
    echo "ERROR: Expected NRO not found at ${NRO_PATH}" >&2
    exit 1
fi

MAGIC="$(python3 -c '
import sys
with open(sys.argv[1], "rb") as f:
    f.seek(0x10)
    print(f.read(4).decode("ascii", errors="replace"))
' "${NRO_PATH}")"

if [[ "${MAGIC}" != "NRO0" ]]; then
    echo "ERROR: Invalid NRO magic at 0x10: ${MAGIC}" >&2
    exit 1
fi

ls -lh "${NRO_PATH}"
echo ">>> Verified NRO0 magic header: ${NRO_PATH}"
