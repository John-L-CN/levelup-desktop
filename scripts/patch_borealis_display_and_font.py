#!/usr/bin/env python3
"""Idempotent source patch for extern/borealis display scaling, HiDPI font atlas, and CJK font fallback."""

from __future__ import annotations

import pathlib
import sys

SENTINEL = "LEVELUP_DISPLAY_AND_FONT_PATCH"
ANDROID_TRANSPARENT_SENTINEL = "LEVELUP_ANDROID_TRANSPARENT_WINDOW_PATCH"
ANDROID_GLES2_ALPHA_SENTINEL = "LEVELUP_ANDROID_GLES2_ALPHA_PATCH"


def patch_file(path: pathlib.Path, replacements: list[tuple[str, str]], label: str) -> str:
    if not path.is_file():
        return f"{label}: skipped (missing)"
    text = path.read_text(encoding="utf-8")
    if SENTINEL in text:
        return f"{label}: already patched"
    updated = text
    for idx, (old, new) in enumerate(replacements):
        if old not in updated:
            raise RuntimeError(f"{label}: anchor #{idx + 1} not found in {path}")
        updated = updated.replace(old, new, 1)
    path.write_text(updated, encoding="utf-8")
    return f"{label}: patched"


def patch_desktop_font(borealis_lib: pathlib.Path) -> str:
    old_inc = """#include <unistd.h>

#include <borealis/core/application.hpp>
#include <borealis/core/assets.hpp>
#include <borealis/platforms/desktop/desktop_font.hpp>"""

    new_inc = """// """ + SENTINEL + """: base-path font resolution, verified CJK fallback chain & diagnostics.
#include <unistd.h>

#include <borealis/core/application.hpp>
#include <borealis/core/assets.hpp>
#include <borealis/platforms/desktop/desktop_font.hpp>
#if defined(__SDL2__) || defined(__SDL3__)
#include <borealis/platforms/sdl/sdl.hpp>
#endif"""

    old_body = """bool DesktopFontLoader::loadFontsExist(NVGcontext* vg, std::vector<std::string> fontPaths, std::string fontName, std::string fallbackFont) {
    for (auto &fontPath: fontPaths) {
        for (auto &fontExt: fontExts) {
            std::string fullPath = fontPath + fontExt;
            if (access(fullPath.c_str(), F_OK) != -1) {
                this->loadFontFromFile(fontName, fullPath);
                if (!fallbackFont.empty()) {
                    nvgAddFallbackFontId(vg, Application::getFont(fallbackFont), Application::getFont(fontName));
                }
                brls::Logger::info("Using {} font: {}", fontName, fullPath);
                return true;
            }
        }
    }
    return false;
}

bool DesktopFontLoader::loadFont(const std::string& name, const std::string& path) {
#ifdef USE_LIBROMFS
    if (path.empty()) return false;
    if (path.rfind("@res/", 0) == 0)
    {
        // font is inside the romfs
        try
        {
            auto& font = romfs::get(path.substr(5));
            if (font.valid() && Application::loadFontFromMemory(name, (void*)font.data(), font.size(), false))
                return true;
        }
        catch (...)
        {
        }
    } else
#endif
    if (access(path.c_str(), F_OK) != -1 && Application::loadFontFromFile(name, path)) {
        return true;
    }

    return false;
}

void DesktopFontLoader::loadFonts()
{
    NVGcontext* vg = brls::Application::getNVGContext();

    // Text font
    if (loadFont(FONT_REGULAR, USER_FONT_PATH))
    {
        // Using internal font as fallback
        if (loadFont("default", INTER_FONT_PATH))
        {
            nvgAddFallbackFontId(vg, Application::getFont(FONT_REGULAR), Application::getFont("default"));
        }
    } else {
        brls::Logger::warning("Cannot find custom font, (Searched at: {})", USER_FONT_PATH);
        brls::Logger::info("Trying to use internal font: {}", INTER_FONT_PATH);
        if (!loadFont(FONT_REGULAR, INTER_FONT_PATH))
        {
            Logger::warning("Failed to load internal font, text may not be displayed");
        }
    }

    // Using system font as fallback
#if defined(__APPLE__) && !defined(IOS)
    std::vector<std::string> koreanFonts = {
        "/System/Library/Fonts/AppleSDGothicNeo",
    };
    std::vector<std::string> simplifiedChineseFonts;
    // {
    //     "/System/Library/Fonts/STHeiti Light", // 黑体
    //     "/System/Library/Fonts/Supplemental/Arial Unicode", // Arial Unicode
    //     "/System/Library/Fonts/Supplemental/Songti", // 宋体
    // };
#elif defined(_WIN32)
    std::string prefix = "C:\\\\Windows\\\\Fonts\\\\";
    char* winDir = getenv("systemroot");
    if (winDir) {
        prefix = std::string{winDir} + "\\\\Fonts\\\\";
    }
    std::vector<std::string> koreanFonts = {
        prefix+"malgun",
    };
    std::vector<std::string> simplifiedChineseFonts = {
        prefix+"msyh",
    };
#elif defined(ANDROID)
    std::vector<std::string> koreanFonts;
    std::vector<std::string> simplifiedChineseFonts = {
        "/system/fonts/NotoSansCJK-Regular",
        "/system/fonts/DroidSansFallback",
        "/system/fonts/NotoSansSC-Regular",
        "/system/fonts/DroidSansChinese",
    };
#else
    std::vector<std::string> koreanFonts;
    std::vector<std::string> simplifiedChineseFonts;
#endif
    if (!simplifiedChineseFonts.empty()) {
        loadFontsExist(vg, simplifiedChineseFonts, FONT_CHINESE_SIMPLIFIED, FONT_REGULAR);
    }
    if (!koreanFonts.empty()) {
        loadFontsExist(vg, koreanFonts, FONT_KOREAN_REGULAR, FONT_REGULAR);
    }

    // Load Emoji
    if (loadFont(FONT_EMOJI, USER_EMOJI_PATH))
    {
        nvgAddFallbackFontId(vg, Application::getFont(FONT_REGULAR), Application::getFont(FONT_EMOJI));
    }

    // bottom bar icons
    if (loadFont(FONT_SWITCH_ICONS, USER_ICON_PATH))
    {
        // User-provided icons
        nvgAddFallbackFontId(vg, Application::getFont(FONT_REGULAR), Application::getFont(FONT_SWITCH_ICONS));
    }
    else
    {
        brls::Logger::warning("Cannot find custom icon, (Searched at: {})", USER_ICON_PATH);
        brls::Logger::info("Trying to use internal icon: {}", INTER_ICON_PATH);
        if (loadFont(FONT_SWITCH_ICONS, INTER_ICON_PATH))
        {
            // Internal icons
            nvgAddFallbackFontId(vg, Application::getFont(FONT_REGULAR), Application::getFont(FONT_SWITCH_ICONS));
        }
        else
        {
            Logger::warning("Failed to load internal icons, bottom bar icons may not be displayed");
        }
    }

    // Material icons
    if (this->loadMaterialFromResources())
    {
        nvgAddFallbackFontId(vg, Application::getFont(FONT_REGULAR), Application::getFont(FONT_MATERIAL_ICONS));
    }
    else
    {
        Logger::error("switch: could not load Material icons font from resources");
    }
}"""

    new_body = """bool DesktopFontLoader::loadFontsExist(NVGcontext* vg, std::vector<std::string> fontPaths, std::string fontName, std::string fallbackFont) {
    for (auto &fontPath: fontPaths) {
        for (auto &fontExt: fontExts) {
            std::string fullPath = fontPath + fontExt;
            if (access(fullPath.c_str(), F_OK) != -1 && this->loadFontFromFile(fontName, fullPath)) {
                if (!fallbackFont.empty() && Application::getFont(fallbackFont) != FONT_INVALID) {
                    nvgAddFallbackFontId(vg, Application::getFont(fallbackFont), Application::getFont(fontName));
                }
                brls::Logger::info("Using {} font: {}", fontName, fullPath);
                return true;
            }
        }
    }
    return false;
}

bool DesktopFontLoader::loadFont(const std::string& name, const std::string& path) {
#ifdef USE_LIBROMFS
    if (path.empty()) return false;
    if (path.rfind("@res/", 0) == 0)
    {
        // font is inside the romfs
        try
        {
            auto& font = romfs::get(path.substr(5));
            if (font.valid() && Application::loadFontFromMemory(name, (void*)font.data(), font.size(), false))
                return true;
        }
        catch (...)
        {
        }
    } else
#endif
    {
        if (access(path.c_str(), F_OK) != -1 && Application::loadFontFromFile(name, path)) {
            return true;
        }
#if defined(__SDL2__) || defined(__SDL3__)
        const bool isAbs = !path.empty() &&
            (path[0] == '/' || path[0] == '\\\\' || (path.size() > 1 && path[1] == ':'));
        if (!path.empty() && !isAbs) {
            const char* base = SDL_GetBasePath();
            if (base && base[0] != '\\0') {
                std::string rel = path;
                if (rel.rfind("./", 0) == 0 || rel.rfind(".\\\\", 0) == 0) {
                    rel = rel.substr(2);
                }
                std::string candidate = std::string(base) + rel;
                const bool ok = (access(candidate.c_str(), F_OK) != -1) &&
                                Application::loadFontFromFile(name, candidate);
#if !defined(__SDL3__)
                SDL_free((void*)base);
#endif
                if (ok) {
                    brls::Logger::info("Loaded {} font from base path: {}", name, candidate);
                    return true;
                }
            } else {
#if !defined(__SDL3__)
                if (base) SDL_free((void*)base);
#endif
            }
        }
#endif
    }

    return false;
}

void DesktopFontLoader::loadFonts()
{
    NVGcontext* vg = brls::Application::getNVGContext();

    // Text font
    if (loadFont(FONT_REGULAR, USER_FONT_PATH))
    {
        brls::Logger::info("Loaded bundled font as {}: {}", FONT_REGULAR, USER_FONT_PATH);
        // Using internal font as fallback for Japanese/symbol glyphs
        if (loadFont("default", INTER_FONT_PATH))
        {
            nvgAddFallbackFontId(vg, Application::getFont(FONT_REGULAR), Application::getFont("default"));
        }
    } else {
        brls::Logger::warning("Cannot find custom font, (Searched at: {})", USER_FONT_PATH);
        brls::Logger::info("Trying to use internal font: {}", INTER_FONT_PATH);
        if (!loadFont(FONT_REGULAR, INTER_FONT_PATH))
        {
            Logger::warning("Failed to load internal font, text may not be displayed");
        }
    }

    // Using system font as fallback
#if defined(__APPLE__) && !defined(IOS)
    std::vector<std::string> koreanFonts = {
        "/System/Library/Fonts/AppleSDGothicNeo",
    };
    std::vector<std::string> simplifiedChineseFonts = {
        "/System/Library/Fonts/PingFang",
        "/System/Library/Fonts/Hiragino Sans GB",
        "/System/Library/Fonts/STHeiti Light",
    };
#elif defined(_WIN32)
    std::string prefix = "C:\\\\Windows\\\\Fonts\\\\";
    char* winDir = getenv("systemroot");
    if (winDir) {
        prefix = std::string{winDir} + "\\\\Fonts\\\\";
    }
    std::vector<std::string> koreanFonts = {
        prefix+"malgun",
    };
    std::vector<std::string> simplifiedChineseFonts = {
        prefix+"msyh",
        prefix+"simhei",
        prefix+"simsun",
        prefix+"Deng",
    };
#elif defined(ANDROID)
    std::vector<std::string> koreanFonts;
    std::vector<std::string> simplifiedChineseFonts = {
        "/system/fonts/NotoSansCJK-Regular",
        "/system/fonts/DroidSansFallbackFull",
        "/system/fonts/DroidSansFallback",
        "/system/fonts/NotoSansSC-Regular",
        "/system/fonts/MiSans-Regular",
        "/system/fonts/HarmonyOS_Sans_SC_Regular",
        "/system/fonts/SysSans-Hans-Regular",
        "/product/fonts/NotoSansCJK-Regular",
        "/system_ext/fonts/NotoSansCJK-Regular",
        "/system/fonts/DroidSansChinese",
    };
#else
    std::vector<std::string> koreanFonts;
    std::vector<std::string> simplifiedChineseFonts = {
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular",
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular",
        "/usr/share/fonts/truetype/wqy/wqy-microhei",
        "/usr/share/fonts/truetype/wqy/wqy-zenhei",
        "/usr/share/fonts/truetype/droid/DroidSansFallbackFull",
        "/usr/share/fonts/truetype/arphic/uming",
        "/usr/share/fonts/opentype/noto/NotoSerifCJK-Regular",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans",
    };
#endif
    if (!simplifiedChineseFonts.empty()) {
        if (Application::getFont(FONT_REGULAR) == FONT_INVALID) {
            loadFontsExist(vg, simplifiedChineseFonts, FONT_REGULAR, "");
        }
        if (Application::getFont(FONT_REGULAR) != FONT_INVALID) {
            loadFontsExist(vg, simplifiedChineseFonts, FONT_CHINESE_SIMPLIFIED, FONT_REGULAR);
        }
    }
    if (!koreanFonts.empty() && Application::getFont(FONT_REGULAR) != FONT_INVALID) {
        loadFontsExist(vg, koreanFonts, FONT_KOREAN_REGULAR, FONT_REGULAR);
    }

    // Load Emoji
    if (loadFont(FONT_EMOJI, USER_EMOJI_PATH) && Application::getFont(FONT_REGULAR) != FONT_INVALID)
    {
        nvgAddFallbackFontId(vg, Application::getFont(FONT_REGULAR), Application::getFont(FONT_EMOJI));
    }

    // bottom bar icons
    if (loadFont(FONT_SWITCH_ICONS, USER_ICON_PATH))
    {
        // User-provided icons
        if (Application::getFont(FONT_REGULAR) != FONT_INVALID) {
            nvgAddFallbackFontId(vg, Application::getFont(FONT_REGULAR), Application::getFont(FONT_SWITCH_ICONS));
        }
    }
    else
    {
        brls::Logger::warning("Cannot find custom icon, (Searched at: {})", USER_ICON_PATH);
        brls::Logger::info("Trying to use internal icon: {}", INTER_ICON_PATH);
        if (loadFont(FONT_SWITCH_ICONS, INTER_ICON_PATH))
        {
            // Internal icons
            if (Application::getFont(FONT_REGULAR) != FONT_INVALID) {
                nvgAddFallbackFontId(vg, Application::getFont(FONT_REGULAR), Application::getFont(FONT_SWITCH_ICONS));
            }
        }
        else
        {
            Logger::warning("Failed to load internal icons, bottom bar icons may not be displayed");
        }
    }

    // Material icons
    if (this->loadMaterialFromResources() ||
        loadFont(FONT_MATERIAL_ICONS, BRLS_ASSET("material/MaterialIcons-Regular.ttf")))
    {
        if (Application::getFont(FONT_REGULAR) != FONT_INVALID) {
            nvgAddFallbackFontId(vg, Application::getFont(FONT_REGULAR), Application::getFont(FONT_MATERIAL_ICONS));
        }
    }
    else
    {
        Logger::error("switch: could not load Material icons font from resources");
    }

    brls::Logger::info("FontLoader ready: regular={} zh={} switch_icons={} material={}",
        Application::getFont(FONT_REGULAR),
        Application::getFont(FONT_CHINESE_SIMPLIFIED),
        Application::getFont(FONT_SWITCH_ICONS),
        Application::getFont(FONT_MATERIAL_ICONS));
}"""

    return patch_file(
        borealis_lib / "lib/platforms/desktop/desktop_font.cpp",
        [(old_inc, new_inc), (old_body, new_body)],
        "desktop_font.cpp",
    )


def patch_nanovg(borealis_lib: pathlib.Path) -> str:
    old_block = """#ifndef NVG_INIT_FONTIMAGE_SIZE
#	if defined(__PSV__) && defined(USE_GLES2)
#		define NVG_INIT_FONTIMAGE_SIZE  240
#	else
#		define NVG_INIT_FONTIMAGE_SIZE 512
#	endif
#endif"""

    new_block = """// """ + SENTINEL + """: larger initial glyph atlas for HiDPI CJK rendering.
#ifndef NVG_INIT_FONTIMAGE_SIZE
#	if defined(__PSV__) && defined(USE_GLES2)
#		define NVG_INIT_FONTIMAGE_SIZE  240
#	else
#		define NVG_INIT_FONTIMAGE_SIZE 1024
#	endif
#endif"""

    return patch_file(
        borealis_lib / "lib/extern/nanovg/nanovg.c",
        [(old_block, new_block)],
        "nanovg.c",
    )


def patch_application_hpp(borealis_lib: pathlib.Path) -> str:
    old_block = """    inline static float windowScale;
    inline static float maximumUIScale = 0.0f;

    /**
     * Caps how large the UI is allowed to grow relative to the design size.
     * Set to 0 to disable the cap.
     */
    static void setMaximumUIScale(float scale);
    static float getMaximumUIScale();"""

    new_block = """    // """ + SENTINEL + """: DPI-aware auto & user UI scaling APIs.
    inline static float windowScale;
    inline static float maximumUIScale = 0.0f;
    inline static float detectedDisplayDpi = 0.0f;
    inline static float detectedDisplayScale = 1.0f;
    inline static int uiScalePercent = 0; // 0 = auto, 75..200 = manual %

    /**
     * Caps how large the UI is allowed to grow relative to the design size.
     * Set to 0 to disable the cap.
     */
    static void setMaximumUIScale(float scale);
    static float getMaximumUIScale();
    static void setDisplayMetrics(float dpi, float osScale);
    static void setUiScalePercent(int percent);
    static int getUiScalePercent();
    static float computeAutoUIScale(int width, int height);"""

    return patch_file(
        borealis_lib / "include/borealis/core/application.hpp",
        [(old_block, new_block)],
        "application.hpp",
    )


def patch_application_cpp(borealis_lib: pathlib.Path) -> str:
    old_frame = """    float scaleFactor = videoContext->getScaleFactor();

    nvgBeginFrame(frameContext.vg, Application::windowWidth, Application::windowHeight, scaleFactor);
    nvgScale(frameContext.vg, Application::windowScale, Application::windowScale);"""

    new_frame = """    float scaleFactor = videoContext->getScaleFactor();

    // """ + SENTINEL + """: non-Metal backends size windowWidth/Height in physical pixels, so avoid double glyph scaling.
#if defined(BOREALIS_USE_METAL)
    nvgBeginFrame(frameContext.vg, Application::windowWidth, Application::windowHeight, scaleFactor);
#else
    (void)scaleFactor;
    nvgBeginFrame(frameContext.vg, Application::windowWidth, Application::windowHeight, 1.0f);
#endif
    nvgScale(frameContext.vg, Application::windowScale, Application::windowScale);"""

    old_scale = """void Application::setWindowSize(int width, int height)
{
    Application::windowWidth  = width;
    Application::windowHeight = height;

    // Rescale UI
    float uncappedWindowScale = (float)width / (float)ORIGINAL_WINDOW_WIDTH;
    bool uiScaleIsCapped = Application::maximumUIScale > 0.0f
        && uncappedWindowScale > Application::maximumUIScale;

    Application::windowScale  = uiScaleIsCapped ? Application::maximumUIScale : uncappedWindowScale;
    Application::contentWidth  = std::ceil((float)width / Application::windowScale);
    Application::contentHeight = std::ceil((float)height / Application::windowScale);

    for (Activity* activity : Application::activitiesStack)
        activity->onWindowSizeChanged();

    brls::Application::setActiveEvent(true);
}"""

    new_scale = """void Application::setDisplayMetrics(float dpi, float osScale)
{
    Application::detectedDisplayDpi   = dpi;
    Application::detectedDisplayScale = osScale > 0.0f ? osScale : 1.0f;
}

void Application::setUiScalePercent(int percent)
{
    int clamped = (percent <= 0) ? 0 : std::clamp(percent, 75, 200);
    if (Application::uiScalePercent == clamped)
        return;
    Application::uiScalePercent = clamped;
    if (Application::windowWidth > 0 && Application::windowHeight > 0)
    {
        Application::setWindowSize(static_cast<int>(Application::windowWidth),
                                   static_cast<int>(Application::windowHeight));
        Application::getWindowSizeChangedEvent()->fire();
    }
}

int Application::getUiScalePercent()
{
    return Application::uiScalePercent;
}

float Application::computeAutoUIScale(int width, int height)
{
    if (width <= 0 || height <= 0)
        return 1.0f;

#ifdef __SWITCH__
    return (float)width / (float)ORIGINAL_WINDOW_WIDTH;
#else
    float dpi = Application::detectedDisplayDpi;
    if (const char* simDpiEnv = std::getenv("LEVELUP_SIMULATE_DPI"); simDpiEnv && simDpiEnv[0] != '\\0')
    {
        char* endp = nullptr;
        float v = std::strtof(simDpiEnv, &endp);
        if (endp != simDpiEnv && v >= 40.0f && v <= 800.0f)
            dpi = v;
    }

    float osScale = Application::detectedDisplayScale;
    if (!(osScale > 0.0f))
        osScale = 1.0f;

    float baseFit = std::min((float)width / (float)ORIGINAL_WINDOW_WIDTH,
                             (float)height / (float)ORIGINAL_WINDOW_HEIGHT);

    // Small pixel-resolution handhelds (e.g. R36S 640x480, RG35XX 640x480, 800x480, 960x544, 480x320, unrotated 480x640)
    if (std::min(width, height) <= 600 && std::max(width, height) <= 960)
    {
        return std::max(0.5f, std::min(1.0f, std::min((float)width / 640.0f, (float)height / 480.0f)));
    }

    if (dpi >= 72.0f && dpi <= 650.0f)
    {
        float diag = std::hypot((float)width, (float)height) / dpi;
        if (diag <= 6.3f)
        {
            // 5"-6" high-DPI phones/handhelds (e.g. 5" 1080p 440ppi -> 2.15x, 6.1" 2400x1080 430ppi -> 2.10x)
            return std::max(1.0f, dpi / 205.0f);
        }
        if (diag <= 9.2f)
        {
            // 6.5"-9" handhelds / mini tablets (Steam Deck 800p 215ppi -> 1.0x, ROG Ally 7" 1080p 315ppi -> 1.40x)
            return std::max(1.0f, dpi / 225.0f);
        }
        // Desktop / Laptop monitors
        //  · 系统已做高 DPI 缩放（Windows 150%/200% 等）：尊重系统比例，只做轻度兜底。
        //  · 系统没缩放（osScale≈1）时逻辑像素 == 物理像素，2K/4K 屏上 13.5px 的
        //    控件/分类标签物理上就是 13.5px，远看必然偏小 → 按分辨率线性放大到舒适字号。
        if (osScale > 1.05f)
        {
            return std::clamp(std::max(osScale, baseFit * 0.6f), 1.0f, 2.5f);
        }
        const float resFit = std::min((float)width / 1920.0f, (float)height / 1080.0f);
        // 0.85 兜住「1080p 全屏去掉任务栏/边框」（如 1920x1009），别掉回 1.0。
        // 1080p -> ~1.4x, 1440p -> 2.0x, 2160p(4K) -> 2.5x（上限）
        if (resFit >= 0.85f)
        {
            return std::clamp(resFit * 1.5f, 1.35f, 2.5f);
        }
        return std::clamp(baseFit, 1.0f, 1.5f);
    }

#ifdef ANDROID
    if (osScale >= 1.25f)
    {
        return std::clamp(osScale * 0.72f, 1.0f, 2.5f);
    }
    return std::max(1.0f, baseFit);
#else
    // DPI 未知（部分平台拿不到物理 DPI）时的桌面兜底，规则与上面一致。
    if (osScale > 1.05f)
    {
        return std::clamp(std::max(osScale, baseFit * 0.6f), 1.0f, 2.5f);
    }
    const float resFit = std::min((float)width / 1920.0f, (float)height / 1080.0f);
    if (resFit >= 0.85f)
    {
        return std::clamp(resFit * 1.5f, 1.35f, 2.5f);
    }
    return std::clamp(baseFit, 1.0f, 1.5f);
#endif
#endif
}

void Application::setWindowSize(int width, int height)
{
    Application::windowWidth  = width;
    Application::windowHeight = height;

#ifdef __SWITCH__
    float uncappedWindowScale = (float)width / (float)ORIGINAL_WINDOW_WIDTH;
    bool uiScaleIsCapped = Application::maximumUIScale > 0.0f
        && uncappedWindowScale > Application::maximumUIScale;

    Application::windowScale  = uiScaleIsCapped ? Application::maximumUIScale : uncappedWindowScale;
#else
    float autoScale = computeAutoUIScale(width, height);
    int effectivePct = Application::uiScalePercent;
    if (effectivePct == 0)
    {
        if (const char* envPct = std::getenv("LEVELUP_UI_SCALE"); envPct && envPct[0] != '\\0')
        {
            char* endp = nullptr;
            long v = std::strtol(envPct, &endp, 10);
            if (endp != envPct && v >= 75 && v <= 200)
                effectivePct = static_cast<int>(v);
        }
    }

    float scale = (effectivePct > 0)
        ? (autoScale * (static_cast<float>(effectivePct) / 100.0f))
        : autoScale;

    if (Application::maximumUIScale > 0.0f && scale > Application::maximumUIScale)
        scale = Application::maximumUIScale;

    if (width > 0 && height > 0)
    {
        float maxSafeScale = std::min((float)width / 560.0f, (float)height / 420.0f);
        if (maxSafeScale > 0.0f)
        {
            scale = std::min(scale, maxSafeScale);
            float minSafeScale = std::min(0.5f, maxSafeScale);
            scale = std::max(scale, std::max(0.25f, minSafeScale));
        }
    }
    if (!(scale > 0.0f))
        scale = 1.0f;

    Application::windowScale = scale;
#endif
    Application::contentWidth  = std::ceil((float)width / Application::windowScale);
    Application::contentHeight = std::ceil((float)height / Application::windowScale);

    Logger::info("Display layout: window={}x{}, dpi={}, osScale={}, uiScalePct={}, windowScale={}, content={}x{}",
        width, height, Application::detectedDisplayDpi, Application::detectedDisplayScale,
        Application::uiScalePercent, Application::windowScale,
        Application::contentWidth, Application::contentHeight);

    for (Activity* activity : Application::activitiesStack)
        activity->onWindowSizeChanged();

    brls::Application::setActiveEvent(true);
}"""

    return patch_file(
        borealis_lib / "lib/core/application.cpp",
        [(old_frame, new_frame), (old_scale, new_scale)],
        "application.cpp",
    )


def patch_sdl_video(borealis_lib: pathlib.Path) -> str:
    old_inc = """#include <borealis/core/application.hpp>
#include <borealis/core/logger.hpp>
#include <borealis/core/thread.hpp>
#include <borealis/platforms/sdl/sdl_video.hpp>"""

    new_inc = """// """ + SENTINEL + """: display DPI/scale detection, small-screen auto fullscreen & LEVELUP_WINDOW_SIZE.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#ifdef ANDROID
#include <jni.h>
#endif

#include <borealis/core/application.hpp>
#include <borealis/core/logger.hpp>
#include <borealis/core/thread.hpp>
#include <borealis/platforms/sdl/sdl_video.hpp>"""

    old_cb = """static double scaleFactor = 1.0;"""
    new_cb = """static double scaleFactor = 1.0;

#ifdef ANDROID
static float queryAndroidPlatformFloat(const char* methodName, float defaultValue)
{
    auto* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    if (!env)
        return defaultValue;
    jclass utilsClass = env->FindClass("org/libsdl/app/PlatformUtils");
    if (env->ExceptionCheck() || utilsClass == nullptr)
    {
        env->ExceptionClear();
        return defaultValue;
    }
    jmethodID jmethod = env->GetStaticMethodID(utilsClass, methodName, "()F");
    if (env->ExceptionCheck() || jmethod == nullptr)
    {
        env->ExceptionClear();
        env->DeleteLocalRef(utilsClass);
        return defaultValue;
    }
    jfloat value = env->CallStaticFloatMethod(utilsClass, jmethod);
    if (env->ExceptionCheck())
    {
        env->ExceptionClear();
        env->DeleteLocalRef(utilsClass);
        return defaultValue;
    }
    env->DeleteLocalRef(utilsClass);
    return static_cast<float>(value);
}
#endif

static void queryDisplayMetrics(SDL_Window* window, double currentScaleFactor, float& outDpi, float& outOsScale)
{
    outDpi     = 0.0f;
    outOsScale = currentScaleFactor > 0.0 ? static_cast<float>(currentScaleFactor) : 1.0f;
#ifdef ANDROID
    (void)window;
    outDpi     = queryAndroidPlatformFloat("getDisplayDpi", 0.0f);
    float dens = queryAndroidPlatformFloat("getDisplayDensity", outOsScale);
    if (dens > 0.0f)
        outOsScale = dens;
#elif defined(__SDL3__)
    float s = window ? SDL_GetWindowDisplayScale(window) : 1.0f;
    if (s > 0.0f)
    {
        outOsScale = s;
        outDpi     = s * 96.0f;
    }
#else
    float ddpi = 0.0f, hdpi = 0.0f, vdpi = 0.0f;
    int dispIdx = window ? SDL_GetWindowDisplayIndex(window) : 0;
    if (dispIdx < 0)
        dispIdx = 0;
    if (SDL_GetDisplayDPI(dispIdx, &ddpi, &hdpi, &vdpi) == 0)
        outDpi = ddpi > 0.0f ? ddpi : hdpi;
#if defined(BOREALIS_USE_D3D11)
    if (D3D11_CONTEXT != nullptr)
    {
        const double d3dScale = D3D11_CONTEXT->getScaleFactor();
        if (d3dScale > 0.0)
            outOsScale = static_cast<float>(d3dScale);
    }
#endif
#endif
}"""

    old_resize = """    Application::onWindowResized(fWidth, fHeight);"""
    new_resize = """    {
        float dispDpi = 0.0f, dispOsScale = 1.0f;
        queryDisplayMetrics(window, scaleFactor, dispDpi, dispOsScale);
        Application::setDisplayMetrics(dispDpi, dispOsScale);
    }
    Application::onWindowResized(fWidth, fHeight);"""

    old_create_pre = """    // Create window
#if defined(__SDL3__)"""
    new_create_pre = """    bool envWindowSizeSet = false;
    if (const char* wsEnv = std::getenv("LEVELUP_WINDOW_SIZE"); wsEnv && wsEnv[0] != '\\0')
    {
        unsigned ew = 0, eh = 0;
        if (std::sscanf(wsEnv, "%ux%u", &ew, &eh) == 2 && ew >= 320 && eh >= 240)
        {
            windowWidth  = ew;
            windowHeight = eh;
            envWindowSizeSet = true;
            VideoContext::FULLSCREEN = false;
        }
    }
#if !defined(ANDROID) && !defined(IOS) && !defined(TVOS) && !defined(VISIONOS) && !defined(__SWITCH__) && !defined(__PSV__)
    if (!envWindowSizeSet && !VideoContext::FULLSCREEN)
    {
        int dispW = 0, dispH = 0;
#if defined(__SDL3__)
        const SDL_DisplayMode* dm = SDL_GetCurrentDisplayMode(SDL_GetPrimaryDisplay());
        if (dm)
        {
            dispW = dm->w;
            dispH = dm->h;
        }
#else
        SDL_DisplayMode dm{};
        if (SDL_GetCurrentDisplayMode(0, &dm) == 0)
        {
            dispW = dm.w;
            dispH = dm.h;
        }
#endif
        if (dispW > 0 && dispH > 0)
        {
            if (std::max(dispW, dispH) <= 1280 && std::min(dispW, dispH) <= 1080)
            {
                VideoContext::FULLSCREEN = true;
                windowWidth  = static_cast<uint32_t>(dispW);
                windowHeight = static_cast<uint32_t>(dispH);
            }
            else if (static_cast<int>(windowWidth) > dispW || static_cast<int>(windowHeight) > dispH)
            {
                float fit = std::min(static_cast<float>(dispW) * 0.85f / static_cast<float>(windowWidth),
                                     static_cast<float>(dispH) * 0.85f / static_cast<float>(windowHeight));
                windowWidth  = std::max<uint32_t>(320, static_cast<uint32_t>(std::lround(windowWidth * fit)));
                windowHeight = std::max<uint32_t>(240, static_cast<uint32_t>(std::lround(windowHeight * fit)));
            }
        }
    }
#endif

    // Create window
#if defined(__SDL3__)"""

    old_setup = """    int fWidth, fHeight;
#ifdef BOREALIS_USE_OPENGL
#if defined(__SDL3__)
    SDL_GetWindowSizeInPixels(window, &fWidth, &fHeight);
#else
    SDL_GL_GetDrawableSize(window, &fWidth, &fHeight);
#endif
    scaleFactor = fWidth * 1.0 / width;
    Application::setWindowSize(fWidth, fHeight);
    glViewport(0, 0, fWidth, fHeight);
#elif defined(BOREALIS_USE_METAL)
#if defined(__SDL3__)
    SDL_GetWindowSizeInPixels(window, &fWidth, &fHeight);
#else
    SDL_Metal_GetDrawableSize(window, &fWidth, &fHeight);
#endif
    scaleFactor = fWidth * 1.0 / width;
    Application::setWindowSize(width, height);
#elif defined(BOREALIS_USE_D3D11)
    sdlGetWindowPixelSize(window, &fWidth, &fHeight);
    scaleFactor      = fWidth * 1.0 / width;
    Application::setWindowSize(fWidth, fHeight);
    D3D11_CONTEXT->onFramebufferSize(fWidth, fHeight);
#endif"""

    new_setup = """    int fWidth, fHeight;
#ifdef BOREALIS_USE_OPENGL
#if defined(__SDL3__)
    SDL_GetWindowSizeInPixels(window, &fWidth, &fHeight);
#else
    SDL_GL_GetDrawableSize(window, &fWidth, &fHeight);
#endif
    scaleFactor = fWidth * 1.0 / width;
    {
        float dispDpi = 0.0f, dispOsScale = 1.0f;
        queryDisplayMetrics(window, scaleFactor, dispDpi, dispOsScale);
        Application::setDisplayMetrics(dispDpi, dispOsScale);
    }
    Application::setWindowSize(fWidth, fHeight);
    glViewport(0, 0, fWidth, fHeight);
#elif defined(BOREALIS_USE_METAL)
#if defined(__SDL3__)
    SDL_GetWindowSizeInPixels(window, &fWidth, &fHeight);
#else
    SDL_Metal_GetDrawableSize(window, &fWidth, &fHeight);
#endif
    scaleFactor = fWidth * 1.0 / width;
    {
        float dispDpi = 0.0f, dispOsScale = 1.0f;
        queryDisplayMetrics(window, scaleFactor, dispDpi, dispOsScale);
        Application::setDisplayMetrics(dispDpi, dispOsScale);
    }
    Application::setWindowSize(width, height);
#elif defined(BOREALIS_USE_D3D11)
    sdlGetWindowPixelSize(window, &fWidth, &fHeight);
    scaleFactor      = fWidth * 1.0 / width;
    {
        float dispDpi = 0.0f, dispOsScale = 1.0f;
        queryDisplayMetrics(window, scaleFactor, dispDpi, dispOsScale);
        Application::setDisplayMetrics(dispDpi, dispOsScale);
    }
    Application::setWindowSize(fWidth, fHeight);
    D3D11_CONTEXT->onFramebufferSize(fWidth, fHeight);
#endif"""

    old_fs = """void SDLVideoContext::fullScreen(bool fs)
{
#if defined(__SDL3__)
    SDL_SetWindowFullscreen(this->window, fs);
#else"""

    new_fs = """void SDLVideoContext::fullScreen(bool fs)
{
    VideoContext::FULLSCREEN = fs;
#if defined(__SDL3__)
    SDL_SetWindowFullscreen(this->window, fs);
#else"""

    return patch_file(
        borealis_lib / "lib/platforms/sdl/sdl_video.cpp",
        [
            (old_inc, new_inc),
            (old_cb, new_cb),
            (old_resize, new_resize),
            (old_create_pre, new_create_pre),
            (old_setup, new_setup),
            (old_fs, new_fs),
        ],
        "sdl_video.cpp",
    )


def patch_sdl_video_android_transparent(borealis_lib: pathlib.Path) -> str:
    path = borealis_lib / "lib/platforms/sdl/sdl_video.cpp"
    if not path.is_file():
        return "sdl_video.cpp(android_transparent): skipped (missing)"
    text = path.read_text(encoding="utf-8")
    if ANDROID_TRANSPARENT_SENTINEL in text:
        return "sdl_video.cpp(android_transparent): already patched"
    old = """#if defined(__SDL3__)
    SDL_WindowFlags windowFlags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;"""
    new = """#if defined(__SDL3__)
    SDL_WindowFlags windowFlags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#if defined(ANDROID)
    // """ + ANDROID_TRANSPARENT_SENTINEL + """: allow SurfaceFlinger to composite
    // translucent GL overlay above the MediaCodec SurfaceView (EGL_PRESENT_OPAQUE_EXT = EGL_FALSE).
    windowFlags |= SDL_WINDOW_TRANSPARENT;
#endif"""
    if old not in text:
        raise RuntimeError(f"sdl_video.cpp(android_transparent): anchor not found in {path}")
    path.write_text(text.replace(old, new, 1), encoding="utf-8")
    return "sdl_video.cpp(android_transparent): patched"


def patch_sdl_video_android_gles2_alpha(borealis_lib: pathlib.Path) -> str:
    path = borealis_lib / "lib/platforms/sdl/sdl_video.cpp"
    if not path.is_file():
        return "sdl_video.cpp(android_gles2_alpha): skipped (missing)"
    text = path.read_text(encoding="utf-8")
    if ANDROID_GLES2_ALPHA_SENTINEL in text:
        return "sdl_video.cpp(android_gles2_alpha): already patched"
    old = """#elif defined(USE_GLES2)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_RETAINED_BACKING, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);"""
    new = """#elif defined(USE_GLES2)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
#if defined(ANDROID)
    // """ + ANDROID_GLES2_ALPHA_SENTINEL + """: request an 8-bit alpha EGL config on Android like
    // the ES3 branch. MediaCodec Surface mode clears this GL layer to transparent;
    // with ALPHA_SIZE 0 the cleared layer is opaque black and hides the video
    // SurfaceView underneath (black screen on phones / in-game).
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
#else
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0);
#endif
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_RETAINED_BACKING, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);"""
    if old not in text:
        raise RuntimeError(f"sdl_video.cpp(android_gles2_alpha): anchor not found in {path}")
    path.write_text(text.replace(old, new, 1), encoding="utf-8")
    return "sdl_video.cpp(android_gles2_alpha): patched"


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: patch_borealis_display_and_font.py <borealis/library>", file=sys.stderr)
        return 1
    borealis_lib = pathlib.Path(sys.argv[1])
    if not borealis_lib.is_dir():
        print(f"skipped (missing {borealis_lib})")
        return 0

    results = [
        patch_desktop_font(borealis_lib),
        patch_nanovg(borealis_lib),
        patch_application_hpp(borealis_lib),
        patch_application_cpp(borealis_lib),
        patch_sdl_video(borealis_lib),
        patch_sdl_video_android_transparent(borealis_lib),
        patch_sdl_video_android_gles2_alpha(borealis_lib),
    ]
    print("; ".join(results))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
