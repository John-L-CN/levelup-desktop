#pragma once

#include <borealis.hpp>
#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

namespace levelup::ui {

inline std::mutex& stbiDecodeMutex() {
    static std::mutex mu;
    return mu;
}

/// 解码任意常见图片（PNG/JPEG/WebP/GIF）并按 maxW/maxH 等比缩小，输出 RGBA8。
inline bool decodeDownscaleToRgba(const uint8_t* data,
                                  size_t size,
                                  int maxW,
                                  int maxH,
                                  std::vector<uint8_t>& outRgba,
                                  int& outW,
                                  int& outH) {
    outRgba.clear();
    outW = 0;
    outH = 0;
    if (!data || size == 0 || size > 16 * 1024 * 1024 || maxW <= 0 || maxH <= 0) {
        return false;
    }

    int srcW = 0;
    int srcH = 0;
    int comp = 0;
    stbi_uc* pixels = nullptr;
    {
        // Borealis Switch builds define -DSTBI_NO_THREAD_LOCALS; serialize stb_image calls.
        std::lock_guard lock(stbiDecodeMutex());
        if (!stbi_info_from_memory(data, static_cast<int>(size), &srcW, &srcH, &comp)) {
            return false;
        }
        if (srcW <= 0 || srcH <= 0 || srcW > 4096 || srcH > 4096) {
            return false;
        }
        pixels = stbi_load_from_memory(data, static_cast<int>(size), &srcW, &srcH, &comp, 4);
    }
    if (!pixels) {
        return false;
    }

    if (srcW <= maxW && srcH <= maxH) {
        outW = srcW;
        outH = srcH;
        outRgba.resize(static_cast<size_t>(srcW) * static_cast<size_t>(srcH) * 4);
        std::memcpy(outRgba.data(), pixels, outRgba.size());
        {
            std::lock_guard lock(stbiDecodeMutex());
            stbi_image_free(pixels);
        }
        return true;
    }

    const double scaleX = static_cast<double>(maxW) / static_cast<double>(srcW);
    const double scaleY = static_cast<double>(maxH) / static_cast<double>(srcH);
    const double scale = std::min(scaleX, scaleY);
    const int dstW = std::max(1, static_cast<int>(std::lround(srcW * scale)));
    const int dstH = std::max(1, static_cast<int>(std::lround(srcH * scale)));

    outRgba.resize(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * 4);

    // 大比例缩小时用面积平均（box filter），避免双线性点采样丢失细节/产生摩尔纹；
    // 小比例缩小仍走双线性（更快也更平滑）。
    if (scale < 0.55) {
        const double stepX = static_cast<double>(srcW) / static_cast<double>(dstW);
        const double stepY = static_cast<double>(srcH) / static_cast<double>(dstH);
        for (int dy = 0; dy < dstH; ++dy) {
            const int sy0 = std::clamp(static_cast<int>(dy * stepY), 0, srcH - 1);
            const int sy1 = std::clamp(static_cast<int>(std::ceil((dy + 1) * stepY)), sy0 + 1, srcH);
            for (int dx = 0; dx < dstW; ++dx) {
                const int sx0 = std::clamp(static_cast<int>(dx * stepX), 0, srcW - 1);
                const int sx1 = std::clamp(static_cast<int>(std::ceil((dx + 1) * stepX)), sx0 + 1, srcW);

                uint32_t acc[4] = {0, 0, 0, 0};
                for (int sy = sy0; sy < sy1; ++sy) {
                    const uint8_t* row = pixels + (static_cast<size_t>(sy) * srcW + sx0) * 4;
                    for (int sx = sx0; sx < sx1; ++sx) {
                        for (int c = 0; c < 4; ++c) {
                            acc[c] += row[(sx - sx0) * 4 + c];
                        }
                    }
                }
                const uint32_t n =
                    static_cast<uint32_t>((sx1 - sx0) * (sy1 - sy0));
                uint8_t* dst = outRgba.data() + (static_cast<size_t>(dy) * dstW + dx) * 4;
                for (int c = 0; c < 4; ++c) {
                    dst[c] = static_cast<uint8_t>(acc[c] / (n > 0 ? n : 1));
                }
            }
        }

        {
            std::lock_guard lock(stbiDecodeMutex());
            stbi_image_free(pixels);
        }
        outW = dstW;
        outH = dstH;
        return true;
    }

    for (int dy = 0; dy < dstH; ++dy) {
        const double fy = dstH > 1
                              ? (static_cast<double>(dy) + 0.5) * static_cast<double>(srcH) /
                                        static_cast<double>(dstH) -
                                    0.5
                              : 0.0;
        const double cy = std::clamp(fy, 0.0, static_cast<double>(srcH - 1));
        const int y0 = static_cast<int>(std::floor(cy));
        const int y1 = std::min(y0 + 1, srcH - 1);
        const double wy = cy - static_cast<double>(y0);

        for (int dx = 0; dx < dstW; ++dx) {
            const double fx = dstW > 1
                                  ? (static_cast<double>(dx) + 0.5) * static_cast<double>(srcW) /
                                            static_cast<double>(dstW) -
                                        0.5
                                  : 0.0;
            const double cx = std::clamp(fx, 0.0, static_cast<double>(srcW - 1));
            const int x0 = static_cast<int>(std::floor(cx));
            const int x1 = std::min(x0 + 1, srcW - 1);
            const double wx = cx - static_cast<double>(x0);

            const uint8_t* p00 = pixels + (static_cast<size_t>(y0) * srcW + x0) * 4;
            const uint8_t* p10 = pixels + (static_cast<size_t>(y0) * srcW + x1) * 4;
            const uint8_t* p01 = pixels + (static_cast<size_t>(y1) * srcW + x0) * 4;
            const uint8_t* p11 = pixels + (static_cast<size_t>(y1) * srcW + x1) * 4;

            uint8_t* dst = outRgba.data() + (static_cast<size_t>(dy) * dstW + dx) * 4;
            for (int c = 0; c < 4; ++c) {
                const double topVal = p00[c] * (1.0 - wx) + p10[c] * wx;
                const double botVal = p01[c] * (1.0 - wx) + p11[c] * wx;
                const double val = topVal * (1.0 - wy) + botVal * wy;
                dst[c] = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(val)), 0, 255));
            }
        }
    }

    {
        std::lock_guard lock(stbiDecodeMutex());
        stbi_image_free(pixels);
    }
    outW = dstW;
    outH = dstH;
    return true;
}

inline void applyRgbaTexture(brls::Image* img, const std::vector<uint8_t>& rgba, int w, int h) {
    if (!img || w <= 0 || h <= 0 ||
        rgba.size() != static_cast<size_t>(w) * static_cast<size_t>(h) * 4) {
        return;
    }
    NVGcontext* vg = brls::Application::getNVGContext();
    if (!vg) {
        return;
    }
    const int tex = nvgCreateImageRGBA(vg, w, h, 0, rgba.data());
    if (tex > 0) {
        img->innerSetImage(tex);
    }
}

} // namespace levelup::ui
