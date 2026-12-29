#pragma once

#include "levelup/ui_feedback.hpp"

#include <borealis.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <limits>
#include <string>
#include <vector>

#ifdef __SWITCH__
#include <switch.h>
#endif

namespace levelup::ui {

/// 贴合 Switch 原生浅/深色系统主题与 Apple 设计语言的配色表。
struct LobbyPalette {
    bool isDark = false;

    // 页面与骨架栏位
    NVGcolor pageBg{};
    NVGcolor creditBarBg{};
    NVGcolor headerBg{};
    NVGcolor catBarBg{};
    NVGcolor footerBg{};
    NVGcolor hairline{};

    // 卡片与图标占位
    NVGcolor cardBg{};
    NVGcolor cardCoverPh{};
    NVGcolor cardBorder{};
    NVGcolor cardBorderFocused{};
    NVGcolor cardShadowInner{};
    NVGcolor cardShadowFocused{};

    // 胶囊控件（搜索框、分类、菜单）
    NVGcolor surfacePill{};
    NVGcolor surfacePillBorder{};
    NVGcolor surfaceHover{};

    // 品牌与强调色（Apple System Blue）
    NVGcolor accent{};
    NVGcolor accentSoftBg{};
    NVGcolor accentText{};

    // 文字层级
    NVGcolor inkPrimary{};
    NVGcolor inkSecondary{};
    NVGcolor inkTertiary{};

    // 账号胶囊（已登录 / 未登录）
    NVGcolor accountAuthedBg{};
    NVGcolor accountAuthedBorder{};
    NVGcolor accountAuthedIcon{};
    NVGcolor accountAuthedText{};

    NVGcolor accountGuestBg{};
    NVGcolor accountGuestBorder{};
    NVGcolor accountGuestIcon{};
    NVGcolor accountGuestText{};

    // 显示模式角标
    NVGcolor modeBadgeBg{};
    NVGcolor modeBadgeText{};

    // 弹窗与浮层
    NVGcolor modalBackdrop{};
    NVGcolor modalBg{};
    NVGcolor modalSurface{};
    NVGcolor modalBorder{};
    NVGcolor modalShadowInner{};

    // 语义色
    NVGcolor dangerText{};
    NVGcolor warnText{};
    NVGcolor successText{};
    NVGcolor biliPink{};
    NVGcolor bannerWarnBg{};
};

inline const LobbyPalette& lightLobbyPalette() {
    static const LobbyPalette p{
        /*isDark*/ false,
        /*pageBg*/ nvgRGB(245, 245, 247),
        /*creditBarBg*/ nvgRGB(238, 240, 245),
        /*headerBg*/ nvgRGB(255, 255, 255),
        /*catBarBg*/ nvgRGB(250, 250, 252),
        /*footerBg*/ nvgRGB(252, 252, 254),
        /*hairline*/ nvgRGBA(15, 23, 42, 24),
        /*cardBg*/ nvgRGB(255, 255, 255),
        /*cardCoverPh*/ nvgRGB(234, 237, 243),
        /*cardBorder*/ nvgRGBA(15, 23, 42, 24),
        /*cardBorderFocused*/ nvgRGBA(0, 122, 255, 200),
        /*cardShadowInner*/ nvgRGBA(15, 23, 42, 34),
        /*cardShadowFocused*/ nvgRGBA(0, 122, 255, 52),
        /*surfacePill*/ nvgRGB(238, 240, 245),
        /*surfacePillBorder*/ nvgRGBA(15, 23, 42, 24),
        /*surfaceHover*/ nvgRGB(229, 233, 240),
        /*accent*/ nvgRGB(0, 122, 255),
        /*accentSoftBg*/ nvgRGB(232, 242, 255),
        /*accentText*/ nvgRGB(0, 102, 224),
        /*inkPrimary*/ nvgRGB(29, 29, 31),
        /*inkSecondary*/ nvgRGB(99, 102, 112),
        /*inkTertiary*/ nvgRGB(142, 142, 147),
        /*accountAuthedBg*/ nvgRGB(232, 247, 238),
        /*accountAuthedBorder*/ nvgRGBA(22, 163, 74, 62),
        /*accountAuthedIcon*/ nvgRGB(22, 163, 74),
        /*accountAuthedText*/ nvgRGB(20, 83, 45),
        /*accountGuestBg*/ nvgRGB(232, 242, 255),
        /*accountGuestBorder*/ nvgRGBA(0, 122, 255, 68),
        /*accountGuestIcon*/ nvgRGB(0, 122, 255),
        /*accountGuestText*/ nvgRGB(0, 98, 210),
        /*modeBadgeBg*/ nvgRGB(232, 242, 255),
        /*modeBadgeText*/ nvgRGB(0, 102, 224),
        /*modalBackdrop*/ nvgRGBA(15, 23, 42, 120),
        /*modalBg*/ nvgRGB(255, 255, 255),
        /*modalSurface*/ nvgRGB(244, 245, 248),
        /*modalBorder*/ nvgRGBA(15, 23, 42, 28),
        /*modalShadowInner*/ nvgRGBA(15, 23, 42, 48),
        /*dangerText*/ nvgRGB(220, 38, 38),
        /*warnText*/ nvgRGB(202, 104, 12),
        /*successText*/ nvgRGB(21, 128, 61),
        /*biliPink*/ nvgRGB(251, 114, 153),
        /*bannerWarnBg*/ nvgRGB(217, 119, 6),
    };
    return p;
}

inline const LobbyPalette& darkLobbyPalette() {
    static const LobbyPalette p{
        /*isDark*/ true,
        /*pageBg*/ nvgRGB(22, 23, 27),
        /*creditBarBg*/ nvgRGB(18, 19, 23),
        /*headerBg*/ nvgRGB(28, 30, 36),
        /*catBarBg*/ nvgRGB(25, 27, 32),
        /*footerBg*/ nvgRGB(24, 26, 31),
        /*hairline*/ nvgRGBA(255, 255, 255, 22),
        /*cardBg*/ nvgRGB(36, 39, 46),
        /*cardCoverPh*/ nvgRGB(28, 30, 36),
        /*cardBorder*/ nvgRGBA(255, 255, 255, 28),
        /*cardBorderFocused*/ nvgRGBA(10, 132, 255, 225),
        /*cardShadowInner*/ nvgRGBA(0, 0, 0, 120),
        /*cardShadowFocused*/ nvgRGBA(10, 132, 255, 72),
        /*surfacePill*/ nvgRGB(46, 50, 60),
        /*surfacePillBorder*/ nvgRGBA(255, 255, 255, 28),
        /*surfaceHover*/ nvgRGB(56, 61, 74),
        /*accent*/ nvgRGB(10, 132, 255),
        /*accentSoftBg*/ nvgRGBA(10, 132, 255, 44),
        /*accentText*/ nvgRGB(96, 182, 255),
        /*inkPrimary*/ nvgRGB(245, 245, 247),
        /*inkSecondary*/ nvgRGB(165, 170, 182),
        /*inkTertiary*/ nvgRGB(116, 122, 135),
        /*accountAuthedBg*/ nvgRGBA(34, 197, 94, 38),
        /*accountAuthedBorder*/ nvgRGBA(74, 222, 128, 72),
        /*accountAuthedIcon*/ nvgRGB(74, 222, 128),
        /*accountAuthedText*/ nvgRGB(220, 252, 231),
        /*accountGuestBg*/ nvgRGBA(10, 132, 255, 42),
        /*accountGuestBorder*/ nvgRGBA(96, 182, 255, 86),
        /*accountGuestIcon*/ nvgRGB(96, 182, 255),
        /*accountGuestText*/ nvgRGB(219, 239, 255),
        /*modeBadgeBg*/ nvgRGBA(10, 132, 255, 36),
        /*modeBadgeText*/ nvgRGB(96, 182, 255),
        /*modalBackdrop*/ nvgRGBA(0, 0, 0, 175),
        /*modalBg*/ nvgRGB(34, 36, 43),
        /*modalSurface*/ nvgRGB(44, 47, 56),
        /*modalBorder*/ nvgRGBA(255, 255, 255, 34),
        /*modalShadowInner*/ nvgRGBA(0, 0, 0, 145),
        /*dangerText*/ nvgRGB(255, 96, 96),
        /*warnText*/ nvgRGB(255, 198, 66),
        /*successText*/ nvgRGB(74, 222, 128),
        /*biliPink*/ nvgRGB(251, 114, 153),
        /*bannerWarnBg*/ nvgRGB(180, 105, 16),
    };
    return p;
}

inline const LobbyPalette& currentLobbyPalette(bool dark) {
    return dark ? darkLobbyPalette() : lightLobbyPalette();
}

/// 将 Borealis 内置浅/深色表调齐到 Switch 原生 + Apple 风调色板，保证按钮、列表项与焦点框风格统一。
inline void installLevelUpBorealisThemes() {
    auto& light = brls::Theme::getLightTheme();
    light.addColor("brls/background", nvgRGB(245, 245, 247));
    light.addColor("brls/text", nvgRGB(29, 29, 31));
    light.addColor("brls/text_disabled", nvgRGB(142, 142, 147));
    light.addColor("brls/accent", nvgRGB(0, 122, 255));
    light.addColor("brls/click_pulse", nvgRGBA(0, 122, 255, 36));
    light.addColor("brls/highlight/background", nvgRGB(255, 255, 255));
    light.addColor("brls/highlight/color1", nvgRGB(0, 122, 255));
    light.addColor("brls/highlight/color2", nvgRGB(72, 196, 255));
    light.addColor("brls/header/border", nvgRGB(224, 226, 232));
    light.addColor("brls/header/rectangle", nvgRGB(0, 122, 255));
    light.addColor("brls/header/subtitle", nvgRGB(116, 120, 128));
    light.addColor("brls/button/primary_enabled_background", nvgRGB(0, 122, 255));
    light.addColor("brls/button/primary_disabled_background", nvgRGB(196, 206, 220));
    light.addColor("brls/button/primary_enabled_text", nvgRGB(255, 255, 255));
    light.addColor("brls/button/primary_disabled_text", nvgRGB(240, 244, 250));
    light.addColor("brls/button/default_enabled_background", nvgRGB(238, 240, 245));
    light.addColor("brls/button/default_disabled_background", nvgRGB(244, 245, 248));
    light.addColor("brls/button/default_enabled_text", nvgRGB(29, 29, 31));
    light.addColor("brls/button/default_disabled_text", nvgRGB(142, 142, 147));
    light.addColor("brls/button/highlight_enabled_text", nvgRGB(0, 102, 224));
    light.addColor("brls/list/listItem_value_color", nvgRGB(0, 102, 224));

    auto& dark = brls::Theme::getDarkTheme();
    dark.addColor("brls/background", nvgRGB(34, 36, 43));
    dark.addColor("brls/text", nvgRGB(245, 245, 247));
    dark.addColor("brls/text_disabled", nvgRGB(116, 122, 135));
    dark.addColor("brls/accent", nvgRGB(10, 132, 255));
    dark.addColor("brls/click_pulse", nvgRGBA(10, 132, 255, 42));
    dark.addColor("brls/highlight/background", nvgRGB(44, 47, 56));
    dark.addColor("brls/highlight/color1", nvgRGB(10, 132, 255));
    dark.addColor("brls/highlight/color2", nvgRGB(84, 226, 255));
    dark.addColor("brls/header/border", nvgRGB(58, 62, 72));
    dark.addColor("brls/header/rectangle", nvgRGB(10, 132, 255));
    dark.addColor("brls/header/subtitle", nvgRGB(165, 170, 182));
    dark.addColor("brls/button/primary_enabled_background", nvgRGB(10, 132, 255));
    dark.addColor("brls/button/primary_disabled_background", nvgRGB(64, 70, 82));
    dark.addColor("brls/button/primary_enabled_text", nvgRGB(255, 255, 255));
    dark.addColor("brls/button/primary_disabled_text", nvgRGB(145, 152, 166));
    dark.addColor("brls/button/default_enabled_background", nvgRGB(50, 54, 64));
    dark.addColor("brls/button/default_disabled_background", nvgRGB(42, 45, 54));
    dark.addColor("brls/button/default_enabled_text", nvgRGB(245, 245, 247));
    dark.addColor("brls/button/default_disabled_text", nvgRGB(116, 122, 135));
    dark.addColor("brls/button/highlight_enabled_text", nvgRGB(96, 182, 255));
    dark.addColor("brls/list/listItem_value_color", nvgRGB(96, 182, 255));

    // 缩短焦点高亮与 ScrollingFrame 居中滚动动画时长（200ms -> 90ms），提升大厅导航跟手度
    brls::Application::getStyle().addMetric("brls/animations/highlight", 90.0f);
}

/// 读取当前 Switch 系统主题（Basic White / Basic Black）并同步 Borealis 主题变体。
inline bool syncSystemDarkTheme() {
    const brls::ThemeVariant current = brls::Application::getThemeVariant();
    bool isDark = (current == brls::ThemeVariant::DARK);
#ifdef __SWITCH__
    ColorSetId colorSetId = ColorSetId_Light;
    if (R_SUCCEEDED(setsysGetColorSetId(&colorSetId))) {
        isDark = (colorSetId == ColorSetId_Dark);
        const brls::ThemeVariant target =
            isDark ? brls::ThemeVariant::DARK : brls::ThemeVariant::LIGHT;
        // SwitchPlatform::setThemeVariant 会调用 videoContext->recordStaticCommands()，
        // 必须在 createWindow() 完成初始化（NVGContext 就绪）且主题确实变化时才调用。
        if (target != current && brls::Application::getNVGContext() != nullptr) {
            if (auto* platform = brls::Application::getPlatform()) {
                platform->setThemeVariant(target);
            }
        }
    }
#endif
    return isDark;
}

/// 矢量图标类型：全部通过 NanoVG 几何路径绘制，绝不依赖系统字体里缺失的符号或 Emoji。
enum class VectorIconKind {
    Menu,
    User,
    Key,
    Search,
    Settings,
    Guide,
    Refresh,
    Trash,
    HomeIcon,
    ChevronRight,
    Download,
    Star,
    Power,
    Timer,
};

/// NanoVG 矢量图标控件（抗锯齿、高分屏锐利、主题色可控）。
class VectorIconView : public brls::View {
  public:
    explicit VectorIconView(VectorIconKind kind = VectorIconKind::Menu,
                            float size = 18.0f,
                            NVGcolor color = nvgRGB(29, 29, 31))
        : m_kind(kind), m_color(color) {
        setIconSize(size);
    }

    void setKind(VectorIconKind kind) { m_kind = kind; }
    void setColor(NVGcolor color) { m_color = color; }

    void setIconSize(float size) {
        m_size = std::max(8.0f, size);
        setDimensions(m_size, m_size);
    }

    void draw(NVGcontext* vg,
              float x,
              float y,
              float width,
              float height,
              brls::Style,
              brls::FrameContext*) override {
        const float s = std::min(width, height);
        if (s <= 1.0f) {
            return;
        }
        const float cx = x + width * 0.5f;
        const float cy = y + height * 0.5f;
        const NVGcolor col = a(m_color);

        nvgSave(vg);
        switch (m_kind) {
        case VectorIconKind::Menu: {
            // 三道圆角横杠，居中对齐，完全不依赖 ☰ 字体字形
            const float barW = s * 0.78f;
            const float barH = std::max(1.8f, s * 0.125f);
            const float step = s * 0.27f;
            const float left = cx - barW * 0.5f;
            nvgFillColor(vg, col);
            for (int i = -1; i <= 1; ++i) {
                nvgBeginPath(vg);
                nvgRoundedRect(vg, left, cy + i * step - barH * 0.5f, barW, barH, barH * 0.5f);
                nvgFill(vg);
            }
            break;
        }
        case VectorIconKind::User: {
            // Apple SF-Symbols 风格人像头像圆框
            const float r = s * 0.44f;
            const float strokeW = std::max(1.3f, s * 0.085f);
            nvgBeginPath(vg);
            nvgCircle(vg, cx, cy, r);
            nvgStrokeWidth(vg, strokeW);
            nvgStrokeColor(vg, col);
            nvgStroke(vg);

            nvgBeginPath(vg);
            nvgCircle(vg, cx, cy - r * 0.22f, r * 0.30f);
            nvgFillColor(vg, col);
            nvgFill(vg);

            nvgBeginPath(vg);
            nvgArc(vg, cx, cy + r * 0.92f, r * 0.66f, 3.60f, 5.82f, NVG_CW);
            nvgClosePath(vg);
            nvgFill(vg);
            break;
        }
        case VectorIconKind::Key: {
            // 矢量钥匙图标（未登录胶囊）
            const float strokeW = std::max(1.4f, s * 0.095f);
            const float bowR = s * 0.20f;
            const float bowX = cx - s * 0.20f;
            nvgBeginPath(vg);
            nvgCircle(vg, bowX, cy, bowR);
            nvgStrokeWidth(vg, strokeW);
            nvgStrokeColor(vg, col);
            nvgStroke(vg);

            const float shaftStart = bowX + bowR;
            const float shaftEnd = cx + s * 0.38f;
            nvgBeginPath(vg);
            nvgMoveTo(vg, shaftStart, cy);
            nvgLineTo(vg, shaftEnd, cy);
            nvgMoveTo(vg, shaftEnd - s * 0.14f, cy);
            nvgLineTo(vg, shaftEnd - s * 0.14f, cy + s * 0.16f);
            nvgMoveTo(vg, shaftEnd - s * 0.02f, cy);
            nvgLineTo(vg, shaftEnd - s * 0.02f, cy + s * 0.13f);
            nvgLineCap(vg, NVG_ROUND);
            nvgStroke(vg);
            break;
        }
        case VectorIconKind::Search: {
            // 放大镜矢量图标
            const float strokeW = std::max(1.5f, s * 0.105f);
            const float r = s * 0.28f;
            const float lx = cx - s * 0.09f;
            const float ly = cy - s * 0.09f;
            nvgBeginPath(vg);
            nvgCircle(vg, lx, ly, r);
            nvgMoveTo(vg, lx + r * 0.72f, ly + r * 0.72f);
            nvgLineTo(vg, cx + s * 0.37f, cy + s * 0.37f);
            nvgStrokeWidth(vg, strokeW);
            nvgStrokeColor(vg, col);
            nvgLineCap(vg, NVG_ROUND);
            nvgStroke(vg);
            break;
        }
        case VectorIconKind::Settings: {
            // Apple 风格三行滑块设置图标
            const float strokeW = std::max(1.4f, s * 0.09f);
            const float halfW = s * 0.38f;
            const float knobR = s * 0.105f;
            const float offsets[3] = {-s * 0.26f, 0.0f, s * 0.26f};
            const float knobs[3] = {-s * 0.14f, s * 0.16f, -s * 0.06f};
            nvgStrokeWidth(vg, strokeW);
            nvgStrokeColor(vg, col);
            nvgLineCap(vg, NVG_ROUND);
            for (int i = 0; i < 3; ++i) {
                const float ly = cy + offsets[i];
                const float kx = cx + knobs[i];
                nvgBeginPath(vg);
                nvgMoveTo(vg, cx - halfW, ly);
                nvgLineTo(vg, kx - knobR, ly);
                nvgMoveTo(vg, kx + knobR, ly);
                nvgLineTo(vg, cx + halfW, ly);
                nvgStroke(vg);

                nvgBeginPath(vg);
                nvgCircle(vg, kx, ly, knobR);
                nvgStroke(vg);
            }
            break;
        }
        case VectorIconKind::Guide: {
            // 手柄轮廓图标（操作说明）
            const float strokeW = std::max(1.4f, s * 0.085f);
            const float bw = s * 0.84f;
            const float bh = s * 0.56f;
            nvgBeginPath(vg);
            nvgRoundedRect(vg, cx - bw * 0.5f, cy - bh * 0.5f, bw, bh, bh * 0.42f);
            nvgStrokeWidth(vg, strokeW);
            nvgStrokeColor(vg, col);
            nvgStroke(vg);

            // 左侧十字方向
            const float dx = cx - bw * 0.23f;
            const float arm = s * 0.10f;
            nvgBeginPath(vg);
            nvgMoveTo(vg, dx - arm, cy);
            nvgLineTo(vg, dx + arm, cy);
            nvgMoveTo(vg, dx, cy - arm);
            nvgLineTo(vg, dx, cy + arm);
            nvgLineCap(vg, NVG_ROUND);
            nvgStroke(vg);

            // 右侧动作键点
            const float rx = cx + bw * 0.22f;
            const float dotR = std::max(1.3f, s * 0.065f);
            nvgFillColor(vg, col);
            nvgBeginPath(vg);
            nvgCircle(vg, rx - s * 0.06f, cy + s * 0.05f, dotR);
            nvgCircle(vg, rx + s * 0.06f, cy - s * 0.05f, dotR);
            nvgFill(vg);
            break;
        }
        case VectorIconKind::Refresh: {
            // 环形刷新箭头
            const float strokeW = std::max(1.4f, s * 0.095f);
            const float r = s * 0.34f;
            nvgBeginPath(vg);
            nvgArc(vg, cx, cy, r, -0.55f, 4.35f, NVG_CW);
            nvgStrokeWidth(vg, strokeW);
            nvgStrokeColor(vg, col);
            nvgLineCap(vg, NVG_ROUND);
            nvgStroke(vg);

            const float ax = cx + r * std::cos(-0.55f);
            const float ay = cy + r * std::sin(-0.55f);
            nvgBeginPath(vg);
            nvgMoveTo(vg, ax - s * 0.14f, ay - s * 0.02f);
            nvgLineTo(vg, ax, ay);
            nvgLineTo(vg, ax + s * 0.01f, ay - s * 0.15f);
            nvgStroke(vg);
            break;
        }
        case VectorIconKind::Trash: {
            // 极简垃圾桶图标
            const float strokeW = std::max(1.4f, s * 0.088f);
            nvgStrokeWidth(vg, strokeW);
            nvgStrokeColor(vg, col);
            nvgLineCap(vg, NVG_ROUND);
            nvgLineJoin(vg, NVG_ROUND);

            const float topY = cy - s * 0.22f;
            nvgBeginPath(vg);
            nvgMoveTo(vg, cx - s * 0.34f, topY);
            nvgLineTo(vg, cx + s * 0.34f, topY);
            nvgMoveTo(vg, cx - s * 0.13f, topY);
            nvgLineTo(vg, cx - s * 0.10f, topY - s * 0.13f);
            nvgLineTo(vg, cx + s * 0.10f, topY - s * 0.13f);
            nvgLineTo(vg, cx + s * 0.13f, topY);
            nvgStroke(vg);

            nvgBeginPath(vg);
            nvgRoundedRect(vg, cx - s * 0.24f, topY, s * 0.48f, s * 0.56f, s * 0.07f);
            nvgStroke(vg);
            break;
        }
        case VectorIconKind::HomeIcon: {
            // 桌面图标（四宫格圆角方块）
            const float strokeW = std::max(1.3f, s * 0.085f);
            const float box = s * 0.28f;
            const float gap = s * 0.12f;
            nvgStrokeWidth(vg, strokeW);
            nvgStrokeColor(vg, col);
            for (int r = 0; r < 2; ++r) {
                for (int c = 0; c < 2; ++c) {
                    const float bx = cx - box - gap * 0.5f + c * (box + gap);
                    const float by = cy - box - gap * 0.5f + r * (box + gap);
                    nvgBeginPath(vg);
                    nvgRoundedRect(vg, bx, by, box, box, s * 0.07f);
                    nvgStroke(vg);
                }
            }
            break;
        }
        case VectorIconKind::ChevronRight: {
            // 右向轻箭头
            const float strokeW = std::max(1.4f, s * 0.10f);
            nvgBeginPath(vg);
            nvgMoveTo(vg, cx - s * 0.14f, cy - s * 0.26f);
            nvgLineTo(vg, cx + s * 0.16f, cy);
            nvgLineTo(vg, cx - s * 0.14f, cy + s * 0.26f);
            nvgStrokeWidth(vg, strokeW);
            nvgStrokeColor(vg, col);
            nvgLineCap(vg, NVG_ROUND);
            nvgLineJoin(vg, NVG_ROUND);
            nvgStroke(vg);
            break;
        }
        case VectorIconKind::Download: {
            // 下载图标：向下箭头 + 底部托盘
            const float strokeW = std::max(1.4f, s * 0.095f);
            nvgStrokeWidth(vg, strokeW);
            nvgStrokeColor(vg, col);
            nvgLineCap(vg, NVG_ROUND);
            nvgLineJoin(vg, NVG_ROUND);

            nvgBeginPath(vg);
            nvgMoveTo(vg, cx, cy - s * 0.34f);
            nvgLineTo(vg, cx, cy + s * 0.12f);
            nvgMoveTo(vg, cx - s * 0.20f, cy - s * 0.05f);
            nvgLineTo(vg, cx, cy + s * 0.14f);
            nvgLineTo(vg, cx + s * 0.20f, cy - s * 0.05f);
            nvgStroke(vg);

            nvgBeginPath(vg);
            nvgMoveTo(vg, cx - s * 0.32f, cy + s * 0.18f);
            nvgLineTo(vg, cx - s * 0.32f, cy + s * 0.32f);
            nvgLineTo(vg, cx + s * 0.32f, cy + s * 0.32f);
            nvgLineTo(vg, cx + s * 0.32f, cy + s * 0.18f);
            nvgStroke(vg);
            break;
        }
        case VectorIconKind::Star: {
            // 五角星矢量图标（收藏角标）
            const float outerR = s * 0.45f;
            const float innerR = outerR * 0.42f;
            constexpr float kPi = 3.14159265f;
            nvgBeginPath(vg);
            for (int i = 0; i < 10; ++i) {
                const float angle = -kPi * 0.5f + static_cast<float>(i) * (kPi / 5.0f);
                const float rad = (i % 2 == 0) ? outerR : innerR;
                const float px = cx + std::cos(angle) * rad;
                const float py = cy + std::sin(angle) * rad;
                if (i == 0) {
                    nvgMoveTo(vg, px, py);
                } else {
                    nvgLineTo(vg, px, py);
                }
            }
            nvgClosePath(vg);
            nvgFillColor(vg, col);
            nvgFill(vg);
            break;
        }
        case VectorIconKind::Timer: {
            // 计时器/秒表矢量图标（官方 2.0.3 左下角游玩时长胶囊）
            const float strokeW = std::max(1.4f, s * 0.10f);
            const float r = s * 0.36f;
            const float dialY = cy + s * 0.06f;
            nvgStrokeWidth(vg, strokeW);
            nvgStrokeColor(vg, col);
            nvgLineCap(vg, NVG_ROUND);
            nvgLineJoin(vg, NVG_ROUND);

            // 顶部小按键
            nvgBeginPath(vg);
            nvgMoveTo(vg, cx - s * 0.14f, cy - s * 0.40f);
            nvgLineTo(vg, cx + s * 0.14f, cy - s * 0.40f);
            nvgStroke(vg);

            // 表盘外圆
            nvgBeginPath(vg);
            nvgCircle(vg, cx, dialY, r);
            nvgStroke(vg);

            // 指针（12 点方向 + 右上斜指）
            nvgBeginPath(vg);
            nvgMoveTo(vg, cx, dialY);
            nvgLineTo(vg, cx, dialY - r * 0.56f);
            nvgMoveTo(vg, cx, dialY);
            nvgLineTo(vg, cx + r * 0.42f, dialY + r * 0.24f);
            nvgStroke(vg);
            break;
        }
        case VectorIconKind::Power: {
            // 电源图标：顶部留缺口的圆环 + 竖线（「退出游戏」用）
            const float r = s * 0.36f;
            constexpr float kDeg = 3.14159265f / 180.0f;
            const float strokeW = std::max(1.4f, s * 0.10f);
            nvgStrokeWidth(vg, strokeW);
            nvgStrokeColor(vg, col);
            nvgLineCap(vg, NVG_ROUND);

            nvgBeginPath(vg);
            nvgArc(vg, cx, cy, r, -55.0f * kDeg, 235.0f * kDeg, NVG_CW);
            nvgStroke(vg);

            nvgBeginPath(vg);
            nvgMoveTo(vg, cx, cy - r * 1.45f);
            nvgLineTo(vg, cx, cy - r * 0.15f);
            nvgStroke(vg);
            break;
        }
        }
        nvgRestore(vg);
    }

  private:
    VectorIconKind m_kind = VectorIconKind::Menu;
    float m_size = 18.0f;
    NVGcolor m_color{};
};

/// 支持 Apple 风格圆角、柔和阴影与描边的容器组件（无 NVG_HOLE 额外指令开销，保障 deko3d 缓冲区安全）。
class StyledSurfaceBox : public brls::Box {
  public:
    explicit StyledSurfaceBox(brls::Axis axis = brls::Axis::COLUMN) : brls::Box(axis) {}

    void setSurfaceColors(NVGcolor fill, NVGcolor border, NVGcolor focusedBorder = nvgRGBA(0, 0, 0, 0)) {
        m_fillColor = fill;
        m_borderColor = border;
        m_focusedBorderColor = focusedBorder;
        m_useVerticalGradient = false;
    }

    void setFocusBackgroundColor(NVGcolor focusedFill) {
        m_focusedFillColor = focusedFill;
        m_hasFocusedFillColor = true;
    }

    void setVerticalGradient(NVGcolor topColor, NVGcolor bottomColor) {
        m_gradTopColor = topColor;
        m_gradBottomColor = bottomColor;
        m_useVerticalGradient = true;
    }

    void setSurfaceRadius(float radius) {
        m_radius = radius;
        m_useCustomRadii = false;
        setCornerRadius(radius);
    }

    void setSurfaceRadii(float tl, float tr, float br, float bl) {
        m_rTL = std::max(0.0f, tl);
        m_rTR = std::max(0.0f, tr);
        m_rBR = std::max(0.0f, br);
        m_rBL = std::max(0.0f, bl);
        m_useCustomRadii = true;
    }
    void setSurfaceBorderWidth(float width) { m_borderWidth = width; }
    void setDrawBorderAfterChildren(bool after) { m_drawBorderAfterChildren = after; }
    void setInnerFocusRing(bool enabled, NVGcolor color = nvgRGBA(255, 255, 255, 165)) {
        m_innerFocusRing = enabled;
        m_innerFocusRingColor = color;
    }

    void setFocusElevation(bool enabled,
                           float liftY = 8.0f,
                           float scale = 1.045f,
                           float focusedBorderWidth = 1.35f,
                           NVGcolor elevationShadowColor = nvgRGBA(15, 23, 42, 105)) {
        m_focusElevationEnabled = enabled;
        m_focusLiftY = std::max(0.0f, liftY);
        m_focusScale = std::max(1.0f, scale);
        m_focusedBorderWidth = std::max(0.5f, focusedBorderWidth);
        m_elevationShadowColor = elevationShadowColor;
    }

    void setSurfaceShadow(bool enabled,
                          NVGcolor shadowColor,
                          NVGcolor focusedShadowColor = nvgRGBA(0, 0, 0, 0),
                          float offsetY = 4.0f,
                          float feather = 14.0f,
                          float spread = 1.0f) {
        m_drawShadow = enabled;
        m_shadowColor = shadowColor;
        m_focusedShadowColor = focusedShadowColor;
        m_shadowOffsetY = offsetY;
        m_shadowFeather = feather;
        m_shadowSpread = spread;
    }

    void setFocusAccentLabel(brls::Label* label, NVGcolor normalColor, NVGcolor focusedColor) {
        if (!label) {
            return;
        }
        m_accentLabels.push_back({label, normalColor, focusedColor});
        label->setTextColor(isFocused() ? focusedColor : normalColor);
    }

    void onFocusGained() override {
        brls::Box::onFocusGained();
        for (const auto& entry : m_accentLabels) {
            if (entry.label) {
                entry.label->setTextColor(entry.focusedColor);
            }
        }
    }

    void onFocusLost() override {
        brls::Box::onFocusLost();
        for (const auto& entry : m_accentLabels) {
            if (entry.label) {
                entry.label->setTextColor(entry.normalColor);
            }
        }
    }

    void draw(NVGcontext* vg,
              float x,
              float y,
              float width,
              float height,
              brls::Style style,
              brls::FrameContext* ctx) override {
        if (width <= 0.5f || height <= 0.5f) {
            brls::Box::draw(vg, x, y, width, height, style, ctx);
            return;
        }

        const bool focusedNow = isFocused();
        const float r = std::clamp(m_radius, 0.0f, std::min(width, height) * 0.5f);

        float elev = 0.0f;
        if (m_focusElevationEnabled) {
            const float target = focusedNow ? 1.0f : 0.0f;
            const auto now = std::chrono::steady_clock::now();
            if (m_hasAnimTick) {
                const float dt = std::clamp(
                    std::chrono::duration<float>(now - m_lastAnimTick).count(), 0.0f, 0.05f);
                constexpr float kAnimDurationSec = 0.11f;
                const float step = dt / kAnimDurationSec;
                if (m_focusAnim < target) {
                    m_focusAnim = std::min(target, m_focusAnim + step);
                } else if (m_focusAnim > target) {
                    m_focusAnim = std::max(target, m_focusAnim - step);
                }
            } else {
                m_focusAnim = target;
                m_hasAnimTick = true;
            }
            m_lastAnimTick = now;
            // Ease-out cubic for natural physical lift
            const float inv = 1.0f - m_focusAnim;
            elev = 1.0f - inv * inv * inv;
        }

        const float liftY = m_focusElevationEnabled ? (m_focusLiftY * elev) : 0.0f;
        const float scale = m_focusElevationEnabled ? (1.0f + (m_focusScale - 1.0f) * elev) : 1.0f;

        nvgSave(vg);
        if (m_drawShadow) {
            if (m_focusElevationEnabled && elev > 0.01f) {
                // 3D 抬高投影：卡片向上抬起的同时阴影留在下方桌面，产生明显的立体悬浮高度差
                const float cx = x + width * 0.5f;
                const float cy = y + height * 0.5f;
                const float sw = width * scale;
                const float sh = height * scale;
                const float sx = cx - sw * 0.5f;
                const float sy = cy - liftY - sh * 0.5f;
                const float sr = r * scale;

                const float spread = 1.0f + 4.5f * elev;
                const float feather = 14.0f + 16.0f * elev;
                const float offY = 2.0f + 12.0f * elev;
                const float pad = spread + feather * 0.65f;

                NVGcolor shCol = m_elevationShadowColor;
                shCol.a *= elev;
                shCol = a(shCol);
                if (shCol.a > 0.001f) {
                    const NVGpaint shPaint = nvgBoxGradient(
                        vg,
                        sx - spread,
                        sy - spread + offY,
                        sw + spread * 2.0f,
                        sh + spread * 2.0f,
                        sr + spread,
                        feather,
                        shCol,
                        nvgRGBA(0, 0, 0, 0));
                    nvgBeginPath(vg);
                    nvgRoundedRect(vg,
                                   sx - pad,
                                   sy - pad + offY,
                                   sw + pad * 2.0f,
                                   sh + pad * 2.0f,
                                   sr + pad * 0.5f);
                    nvgFillPaint(vg, shPaint);
                    nvgFill(vg);
                }
            } else {
                const NVGcolor rawSh =
                    (focusedNow && m_focusedShadowColor.a > 0.001f) ? m_focusedShadowColor : m_shadowColor;
                const NVGcolor shCol = a(rawSh);
                if (shCol.a > 0.001f) {
                    if (focusedNow || m_shadowFeather > 18.0f) {
                        const float spread = focusedNow ? (m_shadowSpread + 1.5f) : m_shadowSpread;
                        const float feather = focusedNow ? (m_shadowFeather + 3.0f) : m_shadowFeather;
                        const float offY = focusedNow ? (m_shadowOffsetY + 1.5f) : m_shadowOffsetY;
                        const float pad = spread + feather * 0.65f;
                        const NVGpaint shPaint = nvgBoxGradient(
                            vg,
                            x - spread,
                            y - spread + offY,
                            width + spread * 2.0f,
                            height + spread * 2.0f,
                            r + spread,
                            feather,
                            shCol,
                            nvgRGBA(0, 0, 0, 0));
                        nvgBeginPath(vg);
                        nvgRoundedRect(vg,
                                       x - pad,
                                       y - pad + offY,
                                       width + pad * 2.0f,
                                       height + pad * 2.0f,
                                       r + pad * 0.5f);
                        nvgFillPaint(vg, shPaint);
                        nvgFill(vg);
                    } else {
                        // 未聚焦卡片使用轻量双层偏移投影，保持立体感同时避免 12~16 张卡片每帧跑 BoxGradient
                        NVGcolor soft = shCol;
                        soft.a *= 0.28f;
                        nvgBeginPath(vg);
                        nvgRoundedRect(vg, x - 1.0f, y + 2.0f, width + 2.0f, height + 2.0f, r + 1.0f);
                        nvgFillColor(vg, soft);
                        nvgFill(vg);

                        NVGcolor inner = shCol;
                        inner.a *= 0.42f;
                        nvgBeginPath(vg);
                        nvgRoundedRect(vg, x, y + 1.0f, width, height + 1.0f, r);
                        nvgFillColor(vg, inner);
                        nvgFill(vg);
                    }
                }
            }
        }

        if (m_focusElevationEnabled && elev > 0.001f) {
            const float cx = x + width * 0.5f;
            const float cy = y + height * 0.5f;
            nvgTranslate(vg, cx, cy - liftY);
            nvgScale(vg, scale, scale);
            nvgTranslate(vg, -cx, -cy);
        }

        // 不透明/半透明填充卡片底色（位于阴影之上）
        NVGcolor activeFill = m_fillColor;
        if (m_hasFocusedFillColor && !m_useVerticalGradient) {
            const float tintT = m_focusElevationEnabled ? elev : (focusedNow ? 1.0f : 0.0f);
            if (tintT > 0.001f) {
                activeFill = nvgRGBAf(
                    m_fillColor.r + (m_focusedFillColor.r - m_fillColor.r) * tintT,
                    m_fillColor.g + (m_focusedFillColor.g - m_fillColor.g) * tintT,
                    m_fillColor.b + (m_focusedFillColor.b - m_fillColor.b) * tintT,
                    m_fillColor.a + (m_focusedFillColor.a - m_fillColor.a) * tintT);
            }
        }
        const NVGcolor fill = a(activeFill);
        if (m_useVerticalGradient || fill.a > 0.001f) {
            nvgBeginPath(vg);
            if (m_useCustomRadii) {
                const float maxR = std::min(width, height) * 0.5f;
                nvgRoundedRectVarying(vg,
                                      x,
                                      y,
                                      width,
                                      height,
                                      std::min(m_rTL, maxR),
                                      std::min(m_rTR, maxR),
                                      std::min(m_rBR, maxR),
                                      std::min(m_rBL, maxR));
            } else {
                nvgRoundedRect(vg, x, y, width, height, r);
            }
            if (m_useVerticalGradient) {
                const NVGpaint grad = nvgLinearGradient(
                    vg, x, y, x, y + height, a(m_gradTopColor), a(m_gradBottomColor));
                nvgFillPaint(vg, grad);
            } else {
                nvgFillColor(vg, fill);
            }
            nvgFill(vg);
        }

        auto drawStroke = [&]() {
            if (m_borderWidth <= 0.0f) {
                return;
            }
            const bool useFocusedStyle =
                (m_focusElevationEnabled ? (elev > 0.05f) : focusedNow) &&
                m_focusedBorderColor.a > 0.001f;
            const NVGcolor rawBr = useFocusedStyle ? m_focusedBorderColor : m_borderColor;
            const NVGcolor br = a(rawBr);
            if (br.a <= 0.001f) {
                return;
            }
            const float ringT = m_focusElevationEnabled ? elev : (focusedNow ? 1.0f : 0.0f);
            if (m_innerFocusRing && ringT > 0.01f) {
                NVGcolor ringCol = a(m_innerFocusRingColor);
                ringCol.a *= ringT;
                if (ringCol.a > 0.001f) {
                    nvgBeginPath(vg);
                    nvgRoundedRect(vg,
                                   x + 2.2f,
                                   y + 2.2f,
                                   width - 4.4f,
                                   height - 4.4f,
                                   std::max(0.0f, r - 2.2f));
                    nvgStrokeWidth(vg, 1.0f);
                    nvgStrokeColor(vg, ringCol);
                    nvgStroke(vg);
                }
            } else if (m_focusElevationEnabled && elev > 0.01f &&
                       (m_focusLiftY > 0.5f || m_focusScale > 1.001f)) {
                // 抬高卡片边缘的极细微高光倒角，增强立体质感
                NVGcolor sheen = a(nvgRGBA(255, 255, 255, 36));
                sheen.a *= elev;
                nvgBeginPath(vg);
                nvgRoundedRect(vg, x + 1.2f, y + 1.2f, width - 2.4f, height - 2.4f, std::max(0.0f, r - 1.2f));
                nvgStrokeWidth(vg, 1.0f);
                nvgStrokeColor(vg, sheen);
                nvgStroke(vg);
            }
            const float bw = useFocusedStyle
                                 ? (m_focusElevationEnabled ? m_focusedBorderWidth
                                                            : std::max(m_borderWidth, 1.5f))
                                 : m_borderWidth;
            nvgBeginPath(vg);
            nvgRoundedRect(vg, x + 0.5f, y + 0.5f, width - 1.0f, height - 1.0f, std::max(0.0f, r - 0.5f));
            nvgStrokeWidth(vg, bw);
            nvgStrokeColor(vg, br);
            nvgStroke(vg);
        };

        if (!m_drawBorderAfterChildren) {
            drawStroke();
        }

        brls::Box::draw(vg, x, y, width, height, style, ctx);

        if (m_drawBorderAfterChildren && m_borderWidth > 0.0f) {
            drawStroke();
        }
        nvgRestore(vg);
    }

  private:
    NVGcolor m_fillColor = nvgRGBA(0, 0, 0, 0);
    NVGcolor m_focusedFillColor = nvgRGBA(0, 0, 0, 0);
    bool m_hasFocusedFillColor = false;
    NVGcolor m_gradTopColor = nvgRGBA(0, 0, 0, 0);
    NVGcolor m_gradBottomColor = nvgRGBA(0, 0, 0, 0);
    bool m_useVerticalGradient = false;
    NVGcolor m_borderColor = nvgRGBA(0, 0, 0, 0);
    NVGcolor m_focusedBorderColor = nvgRGBA(0, 0, 0, 0);
    NVGcolor m_shadowColor = nvgRGBA(0, 0, 0, 0);
    NVGcolor m_focusedShadowColor = nvgRGBA(0, 0, 0, 0);
    NVGcolor m_elevationShadowColor = nvgRGBA(15, 23, 42, 105);

    float m_radius = 14.0f;
    float m_rTL = 0.0f;
    float m_rTR = 0.0f;
    float m_rBR = 0.0f;
    float m_rBL = 0.0f;
    bool m_useCustomRadii = false;
    float m_borderWidth = 1.0f;
    bool m_drawShadow = false;
    bool m_drawBorderAfterChildren = true;
    float m_shadowOffsetY = 4.0f;
    float m_shadowFeather = 14.0f;
    float m_shadowSpread = 1.0f;

    bool m_focusElevationEnabled = false;
    float m_focusLiftY = 8.0f;
    float m_focusScale = 1.045f;
    float m_focusedBorderWidth = 1.35f;
    bool m_innerFocusRing = false;
    NVGcolor m_innerFocusRingColor = nvgRGBA(255, 255, 255, 165);
    float m_focusAnim = 0.0f;
    bool m_hasAnimTick = false;
    std::chrono::steady_clock::time_point m_lastAnimTick{};

    struct FocusAccentLabel {
        brls::Label* label = nullptr;
        NVGcolor normalColor{};
        NVGcolor focusedColor{};
    };
    std::vector<FocusAccentLabel> m_accentLabels;
};

/// 锁定基线字号栅格化倍率，让父容器 nvgScale 动画仅由 GPU 矩阵平滑放大字形而不触发逐帧重排抖动。
class SmoothScaleLabel : public brls::Label {
  public:
    using brls::Label::Label;

    void draw(NVGcontext* vg,
              float x,
              float y,
              float width,
              float height,
              brls::Style style,
              brls::FrameContext* ctx) override {
        const float savedQuality = this->fontQuality;
        float xform[6]{};
        nvgCurrentTransform(vg, xform);
        const float sx = std::sqrt(xform[0] * xform[0] + xform[2] * xform[2]);
        const float sy = std::sqrt(xform[1] * xform[1] + xform[3] * xform[3]);
        const float avgScale = (sx + sy) * 0.5f;
        const float nvgFontScale =
            std::min(static_cast<float>(static_cast<int>(avgScale / 0.01f + 0.5f)) * 0.01f, 4.0f);

        const float winScale =
            brls::Application::windowScale > 0.01f ? brls::Application::windowScale : 1.0f;
        const float baseFontScale =
            std::min(static_cast<float>(static_cast<int>(winScale / 0.01f + 0.5f)) * 0.01f, 4.0f);

        if (nvgFontScale > 0.01f && std::fabs(nvgFontScale - baseFontScale) > 0.001f) {
            const float targetScale = savedQuality * baseFontScale;
            float q = targetScale / nvgFontScale;
            while (nvgFontScale * q < targetScale) {
                q = std::nextafter(q, std::numeric_limits<float>::infinity());
            }
            this->fontQuality = q;
        }

        brls::Label::draw(vg, x, y, width, height, style, ctx);
        this->fontQuality = savedQuality;
    }
};

/// 更新进度条控件（圆角轨道 + 主题强调色填充）。
class UpdateProgressBar : public brls::View {
  public:
    UpdateProgressBar() {
        setHeight(10.0f);
    }

    void setProgress(float progress) {
        m_progress = std::clamp(progress, 0.0f, 1.0f);
    }

    void setColors(NVGcolor trackColor, NVGcolor fillColor) {
        m_trackColor = trackColor;
        m_fillColor = fillColor;
    }

    void draw(NVGcontext* vg,
              float x,
              float y,
              float width,
              float height,
              brls::Style,
              brls::FrameContext*) override {
        if (width <= 1.0f || height <= 1.0f) {
            return;
        }
        const float radius = height * 0.5f;
        nvgSave(vg);
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x, y, width, height, radius);
        nvgFillColor(vg, a(m_trackColor));
        nvgFill(vg);

        const float fillW = width * m_progress;
        if (fillW > 1.0f) {
            const float drawW = std::max(fillW, std::min(width, height));
            nvgBeginPath(vg);
            nvgRoundedRect(vg, x, y, drawW, height, std::min(radius, drawW * 0.5f));
            nvgFillColor(vg, a(m_fillColor));
            nvgFill(vg);
        }
        nvgRestore(vg);
    }

  private:
    float m_progress = 0.0f;
    NVGcolor m_trackColor = nvgRGB(220, 224, 232);
    NVGcolor m_fillColor = nvgRGB(0, 122, 255);
};

/// 带顶部柔和氛围光晕的大厅根容器（Apple tvOS / macOS 展台质感）。
class AmbientRootBox : public brls::Box {
  public:
    explicit AmbientRootBox(brls::Axis axis = brls::Axis::COLUMN) : brls::Box(axis) {}

    void setAmbientColors(NVGcolor baseBg, NVGcolor glowColor) {
        m_baseBg = baseBg;
        m_glowColor = glowColor;
        setBackgroundColor(baseBg);
    }

    void draw(NVGcontext* vg,
              float x,
              float y,
              float width,
              float height,
              brls::Style style,
              brls::FrameContext* ctx) override {
        if (width > 1.0f && height > 1.0f && m_glowColor.a > 0.001f) {
            nvgSave(vg);
            const float cx = x + width * 0.5f;
            const float cy = y + 90.0f;
            const float innerR = width * 0.08f;
            const float outerR = width * 0.62f;
            const NVGpaint glow = nvgRadialGradient(
                vg, cx, cy, innerR, outerR, a(m_glowColor), nvgRGBA(0, 0, 0, 0));
            nvgBeginPath(vg);
            nvgRect(vg, x, y, width, height);
            nvgFillPaint(vg, glow);
            nvgFill(vg);
            nvgRestore(vg);
        }
        brls::Box::draw(vg, x, y, width, height, style, ctx);
    }

  private:
    NVGcolor m_baseBg = nvgRGB(245, 245, 247);
    NVGcolor m_glowColor = nvgRGBA(0, 122, 255, 16);
};

/// Apple 风格圆角胶囊/卡片按钮（细聚焦框 + 轻微抬高，无粗大默认焦点框）。
enum class AppleButtonTone {
    Primary,
    Secondary,
    Destructive,
    /// 中性色未聚焦，获得焦点后才变为强调蓝（用于同一组选项按钮，避免默认蓝底误导焦点）。
    PrimaryWhenFocused,
};

class ApplePillButton : public StyledSurfaceBox {
  public:
    ApplePillButton(const std::string& text,
                    AppleButtonTone tone,
                    const LobbyPalette& pal,
                    float height = 46.0f,
                    float radius = 13.0f)
        : StyledSurfaceBox(brls::Axis::ROW) {
        setHeight(height);
        setPadding(0.0f, 18.0f, 0.0f, 18.0f);
        setAlignItems(brls::AlignItems::CENTER);
        setJustifyContent(brls::JustifyContent::CENTER);
        setSurfaceRadius(radius);
        setSurfaceBorderWidth(1.0f);
        setHideHighlight(true);
        setFocusable(true);

        m_label = new brls::Label();
        m_label->setText(text);
        m_label->setFontSize(16.0f);
        m_label->setSingleLine(true);
        addView(m_label);

        applyTone(tone, pal);
        addGestureRecognizer(new brls::TapGestureRecognizer(this));
    }

    void setText(const std::string& text) {
        if (m_label) {
            m_label->setText(text);
        }
    }

    void setFontSize(float sz) {
        if (m_label) {
            m_label->setFontSize(sz);
        }
    }

    void setTextColor(NVGcolor color) {
        if (m_label) {
            m_label->setTextColor(color);
        }
    }

    void setEnabled(bool enabled) {
        m_enabled = enabled;
        setFocusable(enabled);
        setAlpha(enabled ? 1.0f : 0.45f);
    }

    bool isEnabled() const { return m_enabled; }

    void applyTone(AppleButtonTone tone, const LobbyPalette& pal) {
        setSurfaceShadow(false, nvgRGBA(0, 0, 0, 0));
        if (tone == AppleButtonTone::PrimaryWhenFocused) {
            const NVGcolor focusBorder =
                pal.isDark ? nvgRGBA(135, 206, 255, 245) : nvgRGBA(0, 74, 185, 235);
            setSurfaceColors(pal.surfacePill, pal.surfacePillBorder, focusBorder);
            setFocusBackgroundColor(pal.accent);
            setInnerFocusRing(
                true, pal.isDark ? nvgRGBA(255, 255, 255, 120) : nvgRGBA(255, 255, 255, 165));
            setFocusElevation(true, 0.0f, 1.0f, 1.8f, nvgRGBA(0, 0, 0, 0));
            if (m_label) {
                setFocusAccentLabel(m_label, pal.inkPrimary, nvgRGB(255, 255, 255));
            }
        } else if (tone == AppleButtonTone::Primary) {
            setSurfaceColors(
                pal.accent,
                nvgRGBA(0, 0, 0, 0),
                pal.isDark ? nvgRGBA(135, 206, 255, 245) : nvgRGBA(0, 74, 185, 235));
            setFocusBackgroundColor(pal.isDark ? nvgRGB(28, 146, 255) : nvgRGB(0, 108, 235));
            setInnerFocusRing(
                true, pal.isDark ? nvgRGBA(255, 255, 255, 120) : nvgRGBA(255, 255, 255, 165));
            setFocusElevation(true, 0.0f, 1.0f, 1.8f, nvgRGBA(0, 0, 0, 0));
            if (m_label) {
                m_label->setTextColor(nvgRGB(255, 255, 255));
            }
        } else if (tone == AppleButtonTone::Destructive) {
            const NVGcolor bg =
                pal.isDark ? nvgRGBA(255, 69, 58, 34) : nvgRGBA(220, 38, 38, 20);
            const NVGcolor focusBg =
                pal.isDark ? nvgRGBA(255, 69, 58, 56) : nvgRGBA(220, 38, 38, 34);
            const NVGcolor br =
                pal.isDark ? nvgRGBA(255, 69, 58, 82) : nvgRGBA(220, 38, 38, 56);
            const NVGcolor focBr =
                pal.isDark ? nvgRGBA(255, 96, 96, 230) : nvgRGBA(220, 38, 38, 210);
            setSurfaceColors(bg, br, focBr);
            setFocusBackgroundColor(focusBg);
            setInnerFocusRing(false);
            setFocusElevation(true, 0.0f, 1.0f, 1.5f, nvgRGBA(0, 0, 0, 0));
            if (m_label) {
                m_label->setTextColor(pal.dangerText);
            }
        } else {
            setSurfaceColors(pal.surfacePill, pal.surfacePillBorder, pal.cardBorderFocused);
            setFocusBackgroundColor(pal.isDark ? nvgRGB(60, 65, 78) : nvgRGB(255, 255, 255));
            setInnerFocusRing(false);
            setFocusElevation(true, 0.0f, 1.0f, 1.5f, nvgRGBA(0, 0, 0, 0));
            if (m_label) {
                m_label->setTextColor(pal.inkPrimary);
            }
        }
    }

  private:
    brls::Label* m_label = nullptr;
    bool m_enabled = true;
};

/// iOS / macOS 风格胶囊开关绘制控件（44x26，绿色开启态 + 白色圆钮阴影平滑过渡）。
class AppleSwitchView : public brls::View {
  public:
    AppleSwitchView(bool initialOn, bool isDark)
        : m_on(initialOn), m_isDark(isDark), m_anim(initialOn ? 1.0f : 0.0f) {
        setDimensions(44.0f, 26.0f);
    }

    void setOn(bool on) { m_on = on; }
    bool isOn() const { return m_on; }

    void draw(NVGcontext* vg,
              float x,
              float y,
              float width,
              float height,
              brls::Style,
              brls::FrameContext*) override {
        const float target = m_on ? 1.0f : 0.0f;
        const auto now = std::chrono::steady_clock::now();
        if (m_hasTick) {
            const float dt = std::clamp(
                std::chrono::duration<float>(now - m_lastTick).count(), 0.0f, 0.05f);
            const float step = dt / 0.12f;
            if (m_anim < target) {
                m_anim = std::min(target, m_anim + step);
            } else if (m_anim > target) {
                m_anim = std::max(target, m_anim - step);
            }
        } else {
            m_anim = target;
            m_hasTick = true;
        }
        m_lastTick = now;

        const float inv = 1.0f - m_anim;
        const float t = 1.0f - inv * inv * inv;

        const NVGcolor offCol =
            m_isDark ? nvgRGBA(120, 120, 128, 92) : nvgRGBA(120, 120, 128, 56);
        const NVGcolor onCol = nvgRGB(52, 199, 89); // Apple System Green
        const NVGcolor trackCol = nvgRGBAf(
            offCol.r + (onCol.r - offCol.r) * t,
            offCol.g + (onCol.g - offCol.g) * t,
            offCol.b + (onCol.b - offCol.b) * t,
            offCol.a + (onCol.a - offCol.a) * t);

        const float r = height * 0.5f;
        nvgSave(vg);
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x, y, width, height, r);
        nvgFillColor(vg, a(trackCol));
        nvgFill(vg);

        const float pad = 2.0f;
        const float knobD = height - pad * 2.0f;
        const float knobR = knobD * 0.5f;
        const float travel = width - pad * 2.0f - knobD;
        const float kx = x + pad + travel * t + knobR;
        const float ky = y + height * 0.5f;

        // 旋钮柔和投影
        nvgBeginPath(vg);
        nvgCircle(vg, kx, ky + 1.2f, knobR + 0.5f);
        nvgFillColor(vg, a(nvgRGBA(0, 0, 0, m_isDark ? 90 : 42)));
        nvgFill(vg);

        nvgBeginPath(vg);
        nvgCircle(vg, kx, ky, knobR);
        nvgFillColor(vg, a(nvgRGB(255, 255, 255)));
        nvgFill(vg);
        nvgRestore(vg);
    }

  private:
    bool m_on = false;
    bool m_isDark = false;
    float m_anim = 0.0f;
    bool m_hasTick = false;
    std::chrono::steady_clock::time_point m_lastTick{};
};

/// Apple 设置开关行（无粗蓝框，右侧 iOS 开关）。
class AppleToggleRow : public StyledSurfaceBox {
  public:
    AppleToggleRow(const std::string& title,
                   bool initialOn,
                   const LobbyPalette& pal,
                   std::function<void(bool)> onChanged,
                   float height = 50.0f)
        : StyledSurfaceBox(brls::Axis::ROW), m_on(initialOn), m_onChanged(std::move(onChanged)) {
        setHeight(height);
        setPadding(0.0f, 16.0f, 0.0f, 16.0f);
        setMarginBottom(6.0f);
        setJustifyContent(brls::JustifyContent::SPACE_BETWEEN);
        setAlignItems(brls::AlignItems::CENTER);
        setSurfaceRadius(12.0f);
        setSurfaceColors(pal.modalSurface, pal.hairline, pal.cardBorderFocused);
        setFocusBackgroundColor(pal.isDark ? nvgRGB(54, 58, 69) : nvgRGB(255, 255, 255));
        setSurfaceBorderWidth(1.0f);
        setHideHighlight(true);
        setFocusable(true);
        setFocusElevation(true, 0.0f, 1.0f, 1.35f, nvgRGBA(0, 0, 0, 0));

        auto* lbl = new brls::Label();
        lbl->setText(title);
        lbl->setFontSize(15.5f);
        lbl->setSingleLine(true);
        lbl->setTextColor(pal.inkPrimary);
        lbl->setMarginRight(12.0f);
        addView(lbl);

        m_switch = new AppleSwitchView(initialOn, pal.isDark);
        addView(m_switch);

        registerClickAction([this](brls::View*) {
            setValue(!m_on, true);
            return true;
        });
        addGestureRecognizer(new brls::TapGestureRecognizer(this));
    }

    void setValue(bool on, bool notify = false) {
        m_on = on;
        if (m_switch) {
            m_switch->setOn(on);
        }
        if (notify && m_onChanged) {
            m_onChanged(m_on);
        }
    }

  private:
    bool m_on = false;
    AppleSwitchView* m_switch = nullptr;
    std::function<void(bool)> m_onChanged;
};

/// Apple 风格无极滑动条轨道控件（支持触屏连续拖动/点击 + 手柄方向键微调）。
class AppleSliderView : public brls::View {
  public:
    AppleSliderView(int minVal,
                    int maxVal,
                    int initialVal,
                    const LobbyPalette& pal,
                    std::function<void(int)> onChanged)
        : m_min(minVal),
          m_max(std::max(minVal + 1, maxVal)),
          m_value(std::clamp(initialVal, minVal, std::max(minVal + 1, maxVal))),
          m_isDark(pal.isDark),
          m_trackColor(pal.isDark ? nvgRGBA(255, 255, 255, 36) : nvgRGBA(15, 23, 42, 28)),
          m_fillColor(pal.accent),
          m_onChanged(std::move(onChanged)) {
        setHeight(26.0f);
        setGrow(1.0f);

        addGestureRecognizer(new brls::PanGestureRecognizer(
            [this](brls::PanGestureStatus status, brls::Sound* soundToPlay) {
                if (status.state == brls::GestureState::UNSURE) {
                    if (soundToPlay) *soundToPlay = brls::SOUND_NONE;
                } else if (status.state == brls::GestureState::START ||
                           status.state == brls::GestureState::STAY) {
                    if (soundToPlay) *soundToPlay = brls::SOUND_NONE;
                    applyTouchX(status.position.x);
                } else if (status.state == brls::GestureState::END) {
                    applyTouchX(status.position.x);
                    if (soundToPlay) *soundToPlay = brls::SOUND_SLIDER_RELEASE;
                }
            },
            brls::PanAxis::HORIZONTAL));

        addGestureRecognizer(new brls::TapGestureRecognizer(
            [this](brls::TapGestureStatus status, brls::Sound* soundToPlay) {
                if (status.state == brls::GestureState::UNSURE ||
                    status.state == brls::GestureState::START) {
                    if (soundToPlay) *soundToPlay = brls::SOUND_NONE;
                } else if (status.state == brls::GestureState::END) {
                    applyTouchX(status.position.x);
                    if (soundToPlay) *soundToPlay = brls::SOUND_SLIDER_RELEASE;
                }
            }));
    }

    int value() const { return m_value; }
    int minVal() const { return m_min; }
    int maxVal() const { return m_max; }

    void setValue(int val, bool notify) {
        const int clamped = std::clamp(val, m_min, m_max);
        if (clamped == m_value && notify) {
            return;
        }
        const int prev = m_value;
        m_value = clamped;
        if (notify && m_onChanged) {
            m_onChanged(m_value);
        }
        if (notify && clamped != prev) {
            brls::Application::getAudioPlayer()->play(
                brls::SOUND_SLIDER_TICK,
                levelup::feedback::resolveSliderPitch(clamped, m_min, m_max));
        }
    }

    void draw(NVGcontext* vg,
              float x,
              float y,
              float width,
              float height,
              brls::Style,
              brls::FrameContext*) override {
        if (width <= 20.0f || height <= 4.0f) {
            return;
        }
        const float knobR = 9.0f;
        const float trackX = x + knobR;
        const float trackW = std::max(1.0f, width - knobR * 2.0f);
        const float trackH = 5.0f;
        const float trackY = y + (height - trackH) * 0.5f;
        const float trackR = trackH * 0.5f;

        const float frac = static_cast<float>(m_value - m_min) / static_cast<float>(m_max - m_min);
        const float knobX = trackX + trackW * std::clamp(frac, 0.0f, 1.0f);
        const float knobY = y + height * 0.5f;

        nvgSave(vg);
        // 轨道底色
        nvgBeginPath(vg);
        nvgRoundedRect(vg, trackX, trackY, trackW, trackH, trackR);
        nvgFillColor(vg, a(m_trackColor));
        nvgFill(vg);

        // 蓝色进度填充
        const float fillW = std::max(0.0f, knobX - trackX);
        if (fillW > 1.0f) {
            nvgBeginPath(vg);
            nvgRoundedRect(vg, trackX, trackY, fillW, trackH, trackR);
            nvgFillColor(vg, a(m_fillColor));
            nvgFill(vg);
        }

        // 白色滑块柔和投影 + 圆钮
        nvgBeginPath(vg);
        nvgCircle(vg, knobX, knobY + 1.5f, knobR + 0.8f);
        nvgFillColor(vg, a(nvgRGBA(0, 0, 0, m_isDark ? 120 : 52)));
        nvgFill(vg);

        nvgBeginPath(vg);
        nvgCircle(vg, knobX, knobY, knobR);
        nvgFillColor(vg, a(nvgRGB(255, 255, 255)));
        nvgFill(vg);

        nvgBeginPath(vg);
        nvgCircle(vg, knobX, knobY, knobR - 0.5f);
        nvgStrokeWidth(vg, 0.8f);
        nvgStrokeColor(vg, a(nvgRGBA(15, 23, 42, m_isDark ? 40 : 28)));
        nvgStroke(vg);
        nvgRestore(vg);
    }

  private:
    void applyTouchX(float touchX) {
        const float knobR = 9.0f;
        const float trackX = getX() + knobR;
        const float trackW = std::max(1.0f, getWidth() - knobR * 2.0f);
        const float frac = std::clamp((touchX - trackX) / trackW, 0.0f, 1.0f);
        const int nextVal =
            m_min + static_cast<int>(std::lround(frac * static_cast<float>(m_max - m_min)));
        setValue(nextVal, true);
    }

    int m_min = 0;
    int m_max = 100;
    int m_value = 50;
    bool m_isDark = false;
    NVGcolor m_trackColor{};
    NVGcolor m_fillColor{};
    std::function<void(int)> m_onChanged;
};

/// Apple 风格无极滑动条设置行（支持左/右方向键连续调节与触屏直接滑动）。
class AppleSliderRow : public StyledSurfaceBox {
  public:
    AppleSliderRow(const std::string& title,
                   int minVal,
                   int maxVal,
                   int step,
                   int initialVal,
                   const std::string& unitSuffix,
                   const LobbyPalette& pal,
                   std::function<void(int)> onChanged,
                   float height = 66.0f)
        : StyledSurfaceBox(brls::Axis::COLUMN),
          m_step(std::max(1, step)),
          m_unitSuffix(unitSuffix),
          m_onChanged(std::move(onChanged)) {
        setHeight(height);
        setPadding(9.0f, 16.0f, 8.0f, 16.0f);
        setMarginBottom(6.0f);
        setJustifyContent(brls::JustifyContent::SPACE_BETWEEN);
        setSurfaceRadius(12.0f);
        setSurfaceColors(pal.modalSurface, pal.hairline, pal.cardBorderFocused);
        setFocusBackgroundColor(pal.isDark ? nvgRGB(54, 58, 69) : nvgRGB(255, 255, 255));
        setSurfaceBorderWidth(1.0f);
        setHideHighlight(true);
        setFocusable(true);
        setFocusElevation(true, 0.0f, 1.0f, 1.35f, nvgRGBA(0, 0, 0, 0));

        auto* topRow = new brls::Box(brls::Axis::ROW);
        topRow->setJustifyContent(brls::JustifyContent::SPACE_BETWEEN);
        topRow->setAlignItems(brls::AlignItems::CENTER);

        auto* titleLbl = new brls::Label();
        titleLbl->setText(title);
        titleLbl->setFontSize(15.5f);
        titleLbl->setSingleLine(true);
        titleLbl->setTextColor(pal.inkPrimary);
        topRow->addView(titleLbl);

        m_valueLbl = new brls::Label();
        m_valueLbl->setFontSize(14.5f);
        m_valueLbl->setSingleLine(true);
        m_valueLbl->setTextColor(pal.accentText);
        topRow->addView(m_valueLbl);
        addView(topRow);

        m_slider = new AppleSliderView(
            minVal,
            maxVal,
            initialVal,
            pal,
            [this](int v) {
                updateLabel(v);
                if (m_onChanged) {
                    m_onChanged(v);
                }
            });
        addView(m_slider);
        updateLabel(m_slider->value());

        registerAction(
            "减小",
            brls::BUTTON_NAV_LEFT,
            [this](brls::View*) {
                if (m_slider) {
                    const int before = m_slider->value();
                    m_slider->setValue(before - m_step, true);
                    if (m_slider->value() == before) {
                        playBoundaryErrorIfDue();
                    }
                }
                return true;
            },
            true,
            true,
            brls::SOUND_NONE);

        registerAction(
            "增大",
            brls::BUTTON_NAV_RIGHT,
            [this](brls::View*) {
                if (m_slider) {
                    const int before = m_slider->value();
                    m_slider->setValue(before + m_step, true);
                    if (m_slider->value() == before) {
                        playBoundaryErrorIfDue();
                    }
                }
                return true;
            },
            true,
            true,
            brls::SOUND_NONE);

        registerAction(
            "减小十字键拦截",
            brls::BUTTON_LEFT,
            [](brls::View*) { return true; },
            true,
            true,
            brls::SOUND_NONE);

        registerAction(
            "增大十字键拦截",
            brls::BUTTON_RIGHT,
            [](brls::View*) { return true; },
            true,
            true,
            brls::SOUND_NONE);
    }

  private:
    void updateLabel(int v) {
        if (m_valueLbl) {
            m_valueLbl->setText(std::to_string(v) + m_unitSuffix);
        }
    }

    void playBoundaryErrorIfDue() {
        const auto now = std::chrono::steady_clock::now();
        if (m_lastBoundaryError.time_since_epoch().count() == 0 ||
            std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastBoundaryError).count() >= 120) {
            m_lastBoundaryError = now;
            brls::Application::getAudioPlayer()->play(brls::SOUND_FOCUS_ERROR);
        }
    }

    int m_step = 5;
    std::string m_unitSuffix;
    brls::Label* m_valueLbl = nullptr;
    AppleSliderView* m_slider = nullptr;
    std::function<void(int)> m_onChanged;
    std::chrono::steady_clock::time_point m_lastBoundaryError{};
};

/// Apple 风格单项选择行（右侧当前值 + 轻箭头，点击弹出优雅选项卡，或左右键快速切换）。
class AppleSelectorRow : public StyledSurfaceBox {
  public:
    AppleSelectorRow(const std::string& title,
                     std::vector<std::string> options,
                     int initialIndex,
                     const LobbyPalette& pal,
                     std::function<void(int)> onChanged,
                     float height = 50.0f)
        : StyledSurfaceBox(brls::Axis::ROW),
          m_title(title),
          m_options(std::move(options)),
          m_pal(pal),
          m_onChanged(std::move(onChanged)) {
        if (m_options.empty()) {
            m_options.push_back("-");
        }
        m_index = std::clamp(initialIndex, 0, static_cast<int>(m_options.size()) - 1);

        setHeight(height);
        setPadding(0.0f, 16.0f, 0.0f, 16.0f);
        setMarginBottom(6.0f);
        setJustifyContent(brls::JustifyContent::SPACE_BETWEEN);
        setAlignItems(brls::AlignItems::CENTER);
        setSurfaceRadius(12.0f);
        setSurfaceColors(pal.modalSurface, pal.hairline, pal.cardBorderFocused);
        setFocusBackgroundColor(pal.isDark ? nvgRGB(54, 58, 69) : nvgRGB(255, 255, 255));
        setSurfaceBorderWidth(1.0f);
        setHideHighlight(true);
        setFocusable(true);
        setFocusElevation(true, 0.0f, 1.0f, 1.35f, nvgRGBA(0, 0, 0, 0));

        auto* titleLbl = new brls::Label();
        titleLbl->setText(title);
        titleLbl->setFontSize(15.5f);
        titleLbl->setSingleLine(true);
        titleLbl->setTextColor(pal.inkPrimary);
        titleLbl->setMarginRight(12.0f);
        addView(titleLbl);

        auto* rightBox = new brls::Box(brls::Axis::ROW);
        rightBox->setAlignItems(brls::AlignItems::CENTER);

        m_valLbl = new brls::Label();
        m_valLbl->setText(m_options[static_cast<size_t>(m_index)]);
        m_valLbl->setFontSize(14.5f);
        m_valLbl->setSingleLine(true);
        const float cw =
            brls::Application::contentWidth > 0.0f ? brls::Application::contentWidth : 1280.0f;
        m_valLbl->setMaxWidth(std::min(280.0f, cw * 0.36f));
        m_valLbl->setTextColor(pal.inkSecondary);
        m_valLbl->setMarginRight(8.0f);
        rightBox->addView(m_valLbl);

        auto* chev = new VectorIconView(VectorIconKind::ChevronRight, 13.0f, pal.inkTertiary);
        rightBox->addView(chev);
        addView(rightBox);

        registerClickAction([this](brls::View*) {
            openPicker();
            return true;
        });
        addGestureRecognizer(new brls::TapGestureRecognizer(this));

        registerAction(
            "上一项",
            brls::BUTTON_NAV_LEFT,
            [this](brls::View*) {
                const int n = static_cast<int>(m_options.size());
                setIndex((m_index - 1 + n) % n, true);
                return true;
            },
            true,
            false,
            brls::SOUND_FOCUS_CHANGE);

        registerAction(
            "下一项",
            brls::BUTTON_NAV_RIGHT,
            [this](brls::View*) {
                const int n = static_cast<int>(m_options.size());
                setIndex((m_index + 1) % n, true);
                return true;
            },
            true,
            false,
            brls::SOUND_FOCUS_CHANGE);

        registerAction(
            "上一项十字键拦截",
            brls::BUTTON_LEFT,
            [](brls::View*) { return true; },
            true,
            false,
            brls::SOUND_NONE);

        registerAction(
            "下一项十字键拦截",
            brls::BUTTON_RIGHT,
            [](brls::View*) { return true; },
            true,
            false,
            brls::SOUND_NONE);
    }

    void setIndex(int idx, bool notify) {
        const int clamped = std::clamp(idx, 0, static_cast<int>(m_options.size()) - 1);
        m_index = clamped;
        if (m_valLbl) {
            m_valLbl->setText(m_options[static_cast<size_t>(m_index)]);
        }
        if (notify && m_onChanged) {
            m_onChanged(m_index);
        }
    }

  private:
    class PickerActivity : public brls::Activity {
      public:
        explicit PickerActivity(brls::View* content) : m_content(content) {}
        brls::View* createContentView() override { return m_content; }
        bool isTranslucent() override { return true; }

      private:
        brls::View* m_content = nullptr;
    };

    void openPicker();

    std::string m_title;
    std::vector<std::string> m_options;
    int m_index = 0;
    LobbyPalette m_pal{};
    brls::Label* m_valLbl = nullptr;
    std::function<void(int)> m_onChanged;
};

/// Apple 风格极简滚动容器：隐藏 Borealis 默认压住内容的粗滚动条，
/// 仅在内容超出可视区时于最右侧边距内绘制 3px 半透明胶囊指示器。
class AppleScrollingFrame : public brls::ScrollingFrame {
  public:
    explicit AppleScrollingFrame(bool isDark = false) : m_isDark(isDark) {
        setScrollingIndicatorVisible(false);
    }

    void setDarkTheme(bool isDark) { m_isDark = isDark; }

    /// 上下边缘渐隐：滚出视口的内容淡出，而不是被硬切成半行文字。
    /// 弹窗列表里滚动时最明显 —— 硬切的那半行看起来就像「有个阴影跟着上一条」。
    void setEdgeFade(bool enabled, NVGcolor color, float height = 40.0f) {
        m_fadeEnabled = enabled;
        m_fadeColor = color;
        m_fadeH = std::max(2.0f, height);
    }

    // 开启后焦点移动只原地走行；仅当焦点行接近/超出可视区边缘时才短促滚动，不再每行都居中整页。
    void setEdgeFocusScrollEnabled(bool enabled) {
        m_edgeFocusScroll = enabled;
        if (enabled) {
            setScrollingBehavior(brls::ScrollingBehavior::CENTERED);
        }
    }

    void onChildFocusGained(brls::View* directChild, brls::View* focusedView) override {
        if (!m_edgeFocusScroll) {
            brls::ScrollingFrame::onChildFocusGained(directChild, focusedView);
            return;
        }
        brls::Box::onChildFocusGained(directChild, focusedView);
        childFocused = true;
        scrollFocusedEdgeIntoView(focusedView);
    }

    void draw(NVGcontext* vg,
              float x,
              float y,
              float width,
              float height,
              brls::Style style,
              brls::FrameContext* ctx) override {
        brls::ScrollingFrame::draw(vg, x, y, width, height, style, ctx);

        const float contentH = getContentHeight();
        if (contentH <= height + 1.0f || height <= 1.0f) {
            return;
        }
        const float maxScroll = std::max(1.0f, contentH - height);
        const float offset = std::clamp(getContentOffsetY(), 0.0f, maxScroll);

        if (m_fadeEnabled) {
            const float fadeH = std::min(m_fadeH, height * 0.45f);
            const NVGcolor solid = a(m_fadeColor);
            const NVGcolor clear = nvgRGBAf(solid.r, solid.g, solid.b, 0.0f);
            // 大部分高度完全不透明、只在最外侧淡出：半行文字不会还留一半可见。
            const float solidPart = fadeH * 0.72f;
            const float gradPart = fadeH - solidPart;
            nvgSave(vg);
            if (offset > 0.5f) {
                nvgBeginPath(vg);
                nvgRect(vg, x, y, width, solidPart);
                nvgFillColor(vg, solid);
                nvgFill(vg);
                const NVGpaint g =
                    nvgLinearGradient(vg, x, y + solidPart, x, y + fadeH, solid, clear);
                nvgBeginPath(vg);
                nvgRect(vg, x, y + solidPart, width, gradPart);
                nvgFillPaint(vg, g);
                nvgFill(vg);
            }
            if (offset < maxScroll - 0.5f) {
                const float bottomY = y + height;
                const NVGpaint g = nvgLinearGradient(
                    vg, x, bottomY - fadeH, x, bottomY - gradPart, clear, solid);
                nvgBeginPath(vg);
                nvgRect(vg, x, bottomY - fadeH, width, gradPart);
                nvgFillPaint(vg, g);
                nvgFill(vg);
                nvgBeginPath(vg);
                nvgRect(vg, x, bottomY - solidPart, width, solidPart);
                nvgFillColor(vg, solid);
                nvgFill(vg);
            }
            nvgRestore(vg);
        }

        const float thumbH = std::clamp((height / contentH) * height, 24.0f, height * 0.85f);
        const float frac = std::clamp(offset / maxScroll, 0.0f, 1.0f);
        const float trackPadY = 4.0f;
        const float trackH = std::max(1.0f, height - trackPadY * 2.0f - thumbH);
        const float thumbY = y + trackPadY + trackH * frac;
        const float thumbW = 3.0f;
        const float thumbX = x + width - thumbW - 2.0f;

        nvgSave(vg);
        nvgBeginPath(vg);
        nvgRoundedRect(vg, thumbX, thumbY, thumbW, thumbH, thumbW * 0.5f);
        nvgFillColor(
            vg,
            a(m_isDark ? nvgRGBA(255, 255, 255, 72) : nvgRGBA(15, 23, 42, 58)));
        nvgFill(vg);
        nvgRestore(vg);
    }

  private:
    void scrollFocusedEdgeIntoView(brls::View* focusedView) {
        if (!contentView || !focusedView || focusedView == this) {
            return;
        }
        const float viewH = getHeight();
        if (viewH <= 1.0f || contentView->getHeight() <= viewH) {
            return;
        }

        float itemTop = 0.0f;
        brls::View* cur = focusedView;
        bool insideContent = false;
        while (cur) {
            if (cur == contentView) {
                insideContent = true;
                break;
            }
            itemTop += cur->getLocalY();
            cur = cur->getParent();
        }
        if (!insideContent) {
            return;
        }

        const float offset = getContentOffsetY();
        const float maxScroll = std::max(0.0f, contentView->getHeight() - viewH);
        const float pad = 12.0f;
        float target = offset;
        const float itemBottom = itemTop + focusedView->getHeight();
        if (itemTop < offset + pad) {
            target = itemTop - pad;
        } else if (itemBottom > offset + viewH - pad) {
            target = itemBottom - viewH + pad;
        }
        target = std::clamp(target, 0.0f, maxScroll);
        if (target > offset + 0.5f || target < offset - 0.5f) {
            setContentOffsetY(target, true);
        }
    }

    bool m_isDark = false;
    bool m_fadeEnabled = false;
    NVGcolor m_fadeColor = nvgRGBA(0, 0, 0, 0);
    float m_fadeH = 22.0f;
    bool m_edgeFocusScroll = false;
};

inline void AppleSelectorRow::openPicker() {
    auto* backdrop = new brls::Box(brls::Axis::COLUMN);
    backdrop->setJustifyContent(brls::JustifyContent::CENTER);
    backdrop->setAlignItems(brls::AlignItems::CENTER);
    backdrop->setBackgroundColor(m_pal.modalBackdrop);

    const float cw =
        brls::Application::contentWidth > 0.0f ? brls::Application::contentWidth : 1280.0f;
    const float ch =
        brls::Application::contentHeight > 0.0f ? brls::Application::contentHeight : 720.0f;
    const float panelW = std::min(480.0f, cw * 0.90f);
    const float listH = static_cast<float>(m_options.size()) * 52.0f;
    const float desiredH = 88.0f + listH;
    const float panelH = std::min(desiredH, std::max(200.0f, ch * 0.86f));

    auto* panel = new StyledSurfaceBox(brls::Axis::COLUMN);
    panel->setWidth(panelW);
    panel->setHeight(panelH);
    panel->setPadding(22.0f);
    panel->setSurfaceRadius(20.0f);
    panel->setSurfaceColors(m_pal.modalBg, m_pal.modalBorder);
    panel->setSurfaceBorderWidth(1.0f);
    panel->setSurfaceShadow(
        true, m_pal.modalShadowInner, nvgRGBA(0, 0, 0, 0), 12.0f, 30.0f, 2.0f);
    panel->setAlignItems(brls::AlignItems::STRETCH);

    auto* hdr = new brls::Label();
    hdr->setText(m_title);
    hdr->setFontSize(19.0f);
    hdr->setTextColor(m_pal.inkPrimary);
    hdr->setMarginBottom(14.0f);
    panel->addView(hdr);

    auto closed = std::make_shared<bool>(false);
    auto closePicker = [closed]() {
        if (!*closed) {
            *closed = true;
            brls::sync([]() {
                brls::Application::popActivity(brls::TransitionAnimation::NONE);
            });
        }
    };

    auto* listScroll = new AppleScrollingFrame(m_pal.isDark);
    listScroll->setGrow(1.0f);
    listScroll->setScrollingBehavior(brls::ScrollingBehavior::CENTERED);
    listScroll->setEdgeFade(true, m_pal.modalBg);

    auto* listBox = new brls::Box(brls::Axis::COLUMN);
    listBox->setHeight(brls::View::AUTO);
    listBox->setAlignItems(brls::AlignItems::STRETCH);

    brls::View* firstFocus = nullptr;
    for (int i = 0; i < static_cast<int>(m_options.size()); ++i) {
        const bool selected = (i == m_index);
        auto* row = new StyledSurfaceBox(brls::Axis::ROW);
        row->setHeight(46.0f);
        row->setPadding(0.0f, 16.0f, 0.0f, 16.0f);
        row->setMarginBottom(6.0f);
        row->setJustifyContent(brls::JustifyContent::SPACE_BETWEEN);
        row->setAlignItems(brls::AlignItems::CENTER);
        row->setSurfaceRadius(11.0f);
        row->setSurfaceColors(
            selected ? m_pal.accentSoftBg : m_pal.modalSurface,
            selected ? m_pal.cardBorderFocused : m_pal.hairline,
            m_pal.cardBorderFocused);
        row->setFocusBackgroundColor(
            selected ? m_pal.accentSoftBg
                     : (m_pal.isDark ? nvgRGB(54, 58, 69) : nvgRGB(255, 255, 255)));
        row->setSurfaceBorderWidth(1.0f);
        row->setHideHighlight(true);
        row->setFocusable(true);
        row->setFocusElevation(true, 0.0f, 1.0f, 1.35f, nvgRGBA(0, 0, 0, 0));

        auto* lbl = new brls::Label();
        lbl->setText(m_options[static_cast<size_t>(i)]);
        lbl->setFontSize(14.5f);
        lbl->setSingleLine(true);
        lbl->setMaxWidth(std::max(120.0f, panelW - 96.0f));
        lbl->setTextColor(selected ? m_pal.accentText : m_pal.inkPrimary);
        row->addView(lbl);

        if (selected) {
            auto* dot = new StyledSurfaceBox(brls::Axis::ROW);
            dot->setDimensions(8.0f, 8.0f);
            dot->setSurfaceRadius(4.0f);
            dot->setSurfaceColors(m_pal.accent, nvgRGBA(0, 0, 0, 0));
            dot->setSurfaceBorderWidth(0.0f);
            row->addView(dot);
            firstFocus = row;
        } else if (!firstFocus) {
            firstFocus = row;
        }

        row->registerClickAction([this, i, closePicker](brls::View*) {
            setIndex(i, true);
            closePicker();
            return true;
        });
        row->addGestureRecognizer(new brls::TapGestureRecognizer(row));
        listBox->addView(row);
    }

    listScroll->setContentView(listBox);
    panel->addView(listScroll);

    backdrop->addView(panel);
    backdrop->registerAction(
        "返回",
        brls::BUTTON_B,
        [closePicker](brls::View*) {
            closePicker();
            return true;
        },
        false,
        false,
        brls::SOUND_BACK);

    brls::Application::pushActivity(
        new PickerActivity(backdrop), brls::TransitionAnimation::NONE);
    if (firstFocus) {
        brls::Application::giveFocus(firstFocus);
    }
}

} // namespace levelup::ui
