#!/usr/bin/env bash
set -euo pipefail

# Build minimal H.264 NVDEC-only libavcodec.a + libavutil.a for Nintendo Switch 1
# directly inside devkitPro MSYS2 (or devkitpro/devkita64 container).
# Output prefix: build/deps/switch-ffmpeg-min (never overwrites lib/switch/libav*.a).

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

SRC_DIR="${FFMPEG_SRC_DIR:-${REPO_ROOT}/build/deps/src/ffmpeg-nvtegra}"
WORK_DIR="${FFMPEG_WORK_DIR:-${REPO_ROOT}/build/deps/work/ffmpeg-min}"
PREFIX="${LEVELUP_SWITCH_FFMPEG_PREFIX:-${REPO_ROOT}/build/deps/switch-ffmpeg-min}"
FFMPEG_REPO="${FFMPEG_REPO:-https://github.com/averne/FFmpeg.git}"
FFMPEG_BRANCH="${FFMPEG_BRANCH:-nvtegra}"

export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
export DEVKITA64="${DEVKITA64:-${DEVKITPRO}/devkitA64}"
export PATH="${DEVKITPRO}/tools/bin:${DEVKITA64}/bin:${DEVKITPRO}/portlibs/switch/bin:${PATH}"

if [[ ! -f "${SRC_DIR}/configure" ]]; then
    echo ">>> Cloning ${FFMPEG_REPO} (${FFMPEG_BRANCH}) into ${SRC_DIR}"
    mkdir -p "$(dirname "${SRC_DIR}")"
    git clone --depth 1 --branch "${FFMPEG_BRANCH}" "${FFMPEG_REPO}" "${SRC_DIR}"
fi

# Hard ABI check: must expose direct libnx AVNVTegraMap interface (FFmpeg 7.1 nvtegra)
if ! grep -q "av_nvtegra_frame_get_fbuf_map" "${SRC_DIR}/libavutil/hwcontext_nvtegra.h" || \
   ! grep -q "AV_HWDEVICE_TYPE_NVTEGRA" "${SRC_DIR}/libavutil/hwcontext.h"; then
    echo "ERROR: ${SRC_DIR} does not match Switch 1 direct AVNVTegraMap ABI" >&2
    exit 1
fi

NJOBS="$(nproc)"
mkdir -p "${WORK_DIR}" "${PREFIX}"
cd "${WORK_DIR}"

HOST_CC="gcc"
if ! command -v "${HOST_CC}" >/dev/null 2>&1; then
    # devkitPro MSYS2 does not ship a native host gcc; since hardcoded-tables/doc/programs
    # are disabled, configure only runs compile-only (-c) C11 checks on host_cc.
    HOST_CC="${DEVKITA64}/bin/aarch64-none-elf-gcc"
fi

echo ">>> Configuring minimal Switch 1 FFmpeg (H.264 + h264_nvtegra, host_cc=${HOST_CC}) in ${WORK_DIR}"
"${SRC_DIR}/configure" \
    --prefix="${PREFIX}" \
    --enable-cross-compile \
    --arch=aarch64 \
    --cpu=cortex-a57 \
    --target-os=horizon \
    --host-cc="${HOST_CC}" \
    --cc="${DEVKITA64}/bin/aarch64-none-elf-gcc" \
    --cxx="${DEVKITA64}/bin/aarch64-none-elf-g++" \
    --ar="${DEVKITA64}/bin/aarch64-none-elf-ar" \
    --ranlib="${DEVKITA64}/bin/aarch64-none-elf-ranlib" \
    --nm="${DEVKITA64}/bin/aarch64-none-elf-nm" \
    --strip="${DEVKITA64}/bin/aarch64-none-elf-strip" \
    --extra-cflags="-mcpu=cortex-a57+crypto -mtp=soft -fPIC -ftls-model=local-exec -ffunction-sections -fdata-sections -O2 -DNDEBUG -D__SWITCH__ -isystem ${DEVKITPRO}/libnx/include -isystem ${DEVKITPRO}/portlibs/switch/include" \
    --extra-ldflags="-L${DEVKITPRO}/libnx/lib -L${DEVKITPRO}/portlibs/switch/lib" \
    --enable-gpl \
    --enable-pic \
    --enable-static \
    --disable-shared \
    --disable-debug \
    --disable-stripping \
    --disable-everything \
    --disable-programs \
    --disable-doc \
    --disable-network \
    --disable-autodetect \
    --disable-avdevice \
    --disable-avformat \
    --disable-swscale \
    --disable-swresample \
    --disable-avfilter \
    --disable-postproc \
    --enable-avcodec \
    --enable-avutil \
    --enable-pthreads \
    --enable-nvtegra \
    --enable-decoder=h264 \
    --enable-hwaccel=h264_nvtegra \
    --enable-parser=h264

echo ">>> Building minimal libavcodec.a + libavutil.a (-j${NJOBS})"
make -j"${NJOBS}"
make install

echo ">>> Verifying installed static libraries"
ls -lh "${PREFIX}/lib/libavcodec.a" "${PREFIX}/lib/libavutil.a"
"${DEVKITA64}/bin/aarch64-none-elf-nm" -g --defined-only "${PREFIX}/lib/libavcodec.a" | grep -E "ff_h264_nvtegra_hwaccel|ff_nvtegra_" | head -n 20
"${DEVKITA64}/bin/aarch64-none-elf-nm" -g --defined-only "${PREFIX}/lib/libavutil.a" | grep -E "av_nvtegra_channel_open|av_nvtegra_driver_init|ff_hwcontext_type_nvtegra" | head -n 20
echo ">>> Minimal Switch 1 FFmpeg installed to ${PREFIX}"
