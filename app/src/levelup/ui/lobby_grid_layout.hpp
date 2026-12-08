#pragma once

// 大厅（云游戏网格）自适应布局计算。
//
// 纯逻辑：只吃「逻辑尺寸 + 物理像素尺寸 + UI 缩放」，不依赖 Borealis，
// 因此可以直接被单测（tests/test_lobby_grid_layout.cpp）覆盖。
//
// 设计目标（对应实际反馈）：
//  1. 每行几个游戏由「当前可用宽度 ÷ 卡片期望宽度」算出来，而不是写死
//     560/760/1080/1500/1850 这种断点 —— 断点会让 1371 逻辑宽只能排 5 列、
//     2560 宽的平板只能排 2 列。
//  2. 卡片宽度反算成“正好填满一行”（cols*cardW + (cols-1)*gap == availW），
//     消除行尾那一大块空白。
//  3. 高 DPI 设备（Android 密度、系统缩放把 windowScale 拉高）逻辑宽度会被
//     压窄，所以额外用物理像素宽兜底：卡片物理像素不许超过 kLobbyMaxCardPhysW，
//     否则继续加列，避免 2560×1600 的平板只排 2~3 张巨卡。
//  4. 行数按可用高度自适应：720p 掌机仍是 4 行（保持原布局），竖屏平板 /
//     超高大屏会多排几行，一屏能多看几款。

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace levelup::ui {

/// 卡片纵横比（竖版封面 228x310）。
inline constexpr float kLobbyCardAspect = 310.0f / 228.0f;

/// 一屏看着舒服的卡片逻辑宽度，列数就以它为目标算出来。
inline constexpr float kLobbyPreferredCardW = 224.0f;
/// 卡片逻辑宽度下限（再窄标题就没法读了）。
inline constexpr float kLobbyMinCardW = 132.0f;
/// 卡片逻辑宽度上限（超过就继续加列，而不是把卡片撑成巨无霸）。
inline constexpr float kLobbyMaxCardW = 260.0f;
/// 卡片物理像素上限（掌机 Switch / Android）：沿用既有观感。
/// Switch 底座 1080p 与 Windows 1080p 的逻辑尺寸完全一样（1280×720 / 1.5x），
/// 但电视是沙发距离、掌机是另一套预期，所以这里按平台分别给上限。
inline constexpr float kLobbyMaxCardPhysW = 420.0f;
/// 卡片物理像素上限（桌面 Windows / Linux / macOS）：大屏要「多排几列」，不是「整体放大」。
///
/// 桌面端 auto UI 缩放会先把逻辑宽压到 ~1280（1080p→1.5x、1440p→2.0x、4K→2.5x），
/// 于是逻辑宽算出来的列数恒在 5 左右 —— 这就是「Windows 大屏每行还是 5 个」的根源。
/// 桌面用 300 的物理上限，让物理分辨率真正决定列数（物理卡宽 285~375px，
/// 字号仍跟着 1.5~2.5 倍 UI 缩放走，不会变小）：
///   1080p → 6 列、1440p → 8 列、4K → 10 列
inline constexpr float kLobbyDesktopMaxCardPhysW = 300.0f;

inline constexpr size_t kLobbyMaxCols = 16;
inline constexpr size_t kLobbyMinRows = 4;
inline constexpr size_t kLobbyMaxRows = 7;

// ── 大厅骨架（顶栏 / 分类药丸栏 / 底栏）与其控件的逻辑尺寸 ──────────────────
// 高分大屏（2K / 4K 显示器、电视、笔记本外接屏）上“控件和分类标签太小”是最常见
// 的反馈，所以这些尺寸统一收在这里：computeLobbyLayoutMetrics 的高度预算与
// lobby_activity 的实际绘制共用同一份数字，改一处不会让网格和骨架打架。
inline constexpr float kLobbyHeaderH          = 68.0f;
inline constexpr float kLobbyHeaderHCompact   = 56.0f;
inline constexpr float kLobbyCategoryH        = 58.0f;
inline constexpr float kLobbyCategoryHCompact = 50.0f;
inline constexpr float kLobbyFooterH          = 44.0f;
inline constexpr float kLobbyFooterHCompact   = 38.0f;

// 分类药丸（含 L/R 肩键提示胶囊）
inline constexpr float kLobbyPillH           = 34.0f;
inline constexpr float kLobbyPillFont        = 15.0f;
inline constexpr float kLobbyPillPadX        = 15.0f;
inline constexpr float kLobbyPillGap         = 6.0f;
inline constexpr float kLobbyPillRadius      = 17.0f;
inline constexpr float kLobbyShoulderCapH    = 26.0f;
inline constexpr float kLobbyShoulderCapMinW = 30.0f;
inline constexpr float kLobbyShoulderCapFont = 12.5f;

// 底栏按键提示
inline constexpr float kLobbyKeycapH    = 24.0f;
inline constexpr float kLobbyKeycapMinW = 24.0f;
inline constexpr float kLobbyKeycapFont = 12.5f;
inline constexpr float kLobbyHintFont   = 13.5f;

/// 分类标签栏（横向滚动）的目标滚动偏移：把当前选中的药丸尽量摆到可视区中央。
///
/// 小窗口（640×480 / 800×600）或分类很多时，标签条总宽会超过标签栏的可视宽度，
/// 右侧的「我的收藏」「分类 N」会被裁掉。标签栏是横向滚动的 HScrollingFrame，这里算出
/// 应该滚到哪一像素：`pillLeft` / `pillWidth` 用药丸在标签条内的实际布局值。
///
/// 返回 0 表示内容放得下、不需要滚动；否则结果夹在 [0, contentW - viewW] 内。
inline float computeCategoryStripScrollTarget(float pillLeft,
                                              float pillWidth,
                                              float viewW,
                                              float contentW) {
    if (!(viewW > 0.0f) || !(contentW > 0.0f) || contentW <= viewW + 0.5f) {
        return 0.0f;
    }
    const float maxOffset = contentW - viewW;
    const float pillCenter = pillLeft + std::max(0.0f, pillWidth) * 0.5f;
    return std::clamp(pillCenter - viewW * 0.5f, 0.0f, maxOffset);
}

struct LobbyLayoutInput {
    /// Borealis 逻辑尺寸（Application::contentWidth / contentHeight）。
    float contentW = 1280.0f;
    float contentH = 720.0f;
    /// 物理像素尺寸（Application::windowWidth / windowHeight），未知传 0。
    float windowW = 0.0f;
    float windowH = 0.0f;
    /// Application::windowScale。
    float windowScale = 1.0f;
    /// 卡片物理像素上限：掌机/Android 传 kLobbyMaxCardPhysW（420），
    /// 桌面（Windows / Linux / macOS）传 kLobbyDesktopMaxCardPhysW（300）让大屏多排几列。
    float maxCardPhysW = kLobbyMaxCardPhysW;
};

struct LobbyLayoutMetrics {
    float contentW = 1280.0f;
    float contentH = 720.0f;
    float physW = 1280.0f;
    float physH = 720.0f;
    float scale = 1.0f;

    size_t cols = 5;
    size_t rows = 4;
    size_t gamesPerPage = 20;

    float horizPad = 28.0f;
    /// 同一行里卡片之间的间隔（行尾不留，所以整行正好铺满）。
    float colGap = 16.0f;
    /// 行与行之间的垂直间隔（沿用旧卡片上下 8px 边距 + 行 4px 的观感）。
    float rowGap = 16.0f;

    float cardW = 228.0f;
    float cardH = 310.0f;
    /// cols*cardW + (cols-1)*colGap，用来自检“是否铺满可用宽度”。
    float gridW = 0.0f;

    float titleFontSize = 17.5f;
    float tagFontSize = 12.0f;

    bool compactHeader = false;
    bool showModeBadge = true;
    bool showFooterHints = true;
    bool compactCredit = false;

    /// 网格可用宽度（扣掉左右内边距）。
    float availW() const {
        return std::max(240.0f, contentW - 2.0f * horizPad);
    }

    /// 整行是否铺满（允许 1 逻辑像素的浮点误差）。
    bool fillsWidth() const {
        return gridW + 1.0f >= availW();
    }

    /// 卡片在屏上的物理像素宽度。
    float cardPhysW() const {
        return cardW * scale;
    }
};

inline LobbyLayoutMetrics computeLobbyLayoutMetrics(const LobbyLayoutInput& in) {
    LobbyLayoutMetrics m;

    m.contentW = (in.contentW > 100.0f) ? in.contentW : 1280.0f;
    m.contentH = (in.contentH > 100.0f) ? in.contentH : 720.0f;
    m.scale = (in.windowScale > 0.05f && in.windowScale < 8.0f) ? in.windowScale : 1.0f;
    m.physW = (in.windowW > 100.0f) ? in.windowW : m.contentW * m.scale;
    m.physH = (in.windowH > 100.0f) ? in.windowH : m.contentH * m.scale;

    m.compactHeader = m.contentW < 760.0f;
    m.showModeBadge = m.contentW >= 720.0f;
    // 按键提示胶囊放大后一屏要更宽才放得下 6 组，避免和署名条 / 计数挤在一起。
    m.showFooterHints = m.contentW >= 1040.0f;
    m.compactCredit = m.contentW < 560.0f;

    m.horizPad = m.compactHeader ? 12.0f : (m.contentW < 1000.0f ? 18.0f : 28.0f);
    m.colGap = m.compactHeader ? 10.0f : (m.contentW < 1000.0f ? 12.0f : 16.0f);
    m.rowGap = m.compactHeader ? 12.0f : 16.0f;

    const float availW = m.availW();
    const float gap = m.colGap;

    // n 列时每张卡片能拿到的逻辑宽度。
    auto cardWidthForCols = [&](size_t n) -> float {
        return (availW - static_cast<float>(n - 1) * gap) / static_cast<float>(n);
    };
    // “卡片宽度 = cardW”对应的列数：四舍五入 / 向上取整 / 向下取整三种口径。
    auto colsRound = [&](float cardW) -> size_t {
        const long long n =
            std::lround((availW + gap) / std::max(1.0f, cardW + gap));
        return static_cast<size_t>(std::max<long long>(1, n));
    };
    auto colsCeil = [&](float cardW) -> size_t {
        const long long n = static_cast<long long>(
            std::ceil((availW + gap) / std::max(1.0f, cardW + gap) - 1e-4f));
        return static_cast<size_t>(std::max<long long>(1, n));
    };
    auto colsFloor = [&](float cardW) -> size_t {
        const long long n = static_cast<long long>(
            std::floor((availW + gap) / std::max(1.0f, cardW + gap) + 1e-4f));
        return static_cast<size_t>(std::max<long long>(1, n));
    };

    // 1) 以“期望卡片宽度”折算列数。
    size_t cols = colsRound(kLobbyPreferredCardW);

    // 2) 卡片不能宽过上限：大屏应该多摆几列，而不是把卡片放大。
    cols = std::max(cols, colsCeil(kLobbyMaxCardW));

    // 3) 高 DPI / 大屏兜底：按物理像素判断，卡片物理宽度超过上限就继续加列。
    //    上限按平台给（桌面 300 → 大屏多排几列；掌机/Android 420 → 沿用既有观感）。
    {
        const float maxCardPhysW =
            (in.maxCardPhysW > 40.0f) ? in.maxCardPhysW : kLobbyMaxCardPhysW;
        const float gapPhys = gap * m.scale;
        const float physAvail = std::max(240.0f, m.physW - 2.0f * m.horizPad * m.scale);
        const float physSlot = std::max(1.0f, maxCardPhysW + gapPhys);
        const long long physCols =
            static_cast<long long>(std::ceil((physAvail + gapPhys) / physSlot - 1e-4f));
        cols = std::max(cols, static_cast<size_t>(std::max<long long>(1, physCols)));
    }

    // 4) 列数上限：卡片不能窄过可读下限；同时硬限 kLobbyMaxCols。
    cols = std::min(cols, colsFloor(kLobbyMinCardW));
    cols = std::min(cols, kLobbyMaxCols);
    cols = std::max<size_t>(cols, 1);

    // 5) 反算卡片宽度：整行正好铺满（cols*cardW + (cols-1)*gap == availW）。
    m.cols = cols;
    m.cardW = cardWidthForCols(cols);
    m.cardH = std::round(m.cardW * kLobbyCardAspect);
    m.gridW = m.cardW * static_cast<float>(cols) + static_cast<float>(cols - 1) * gap;

    // 6) 行数：按屏幕可用高度自适应（720p 仍是 4 行，竖屏 / 超高屏会多排）。
    //    骨架条高度与 lobby_activity 的实际绘制保持一致（高分大屏上分类药丸、
    //    按键提示都放大了一档，这里不能还是旧数字，否则网格预算会把内容顶出去）。
    const float headerH = m.compactHeader ? kLobbyHeaderHCompact : kLobbyHeaderH;
    const float categoryH = m.compactHeader ? kLobbyCategoryHCompact : kLobbyCategoryH;
    const float footerH = m.compactHeader ? kLobbyFooterHCompact : kLobbyFooterH;
    const float gridVertPad = 16.0f + 24.0f; // 网格上下内边距
    const float gridH = std::max(120.0f, m.contentH - headerH - categoryH - footerH - gridVertPad);
    long long rowsByHeight =
        static_cast<long long>(std::floor((gridH + m.rowGap) / std::max(1.0f, m.cardH + m.rowGap)));
    rowsByHeight = std::max<long long>(rowsByHeight, static_cast<long long>(kLobbyMinRows));
    rowsByHeight = std::min<long long>(rowsByHeight, static_cast<long long>(kLobbyMaxRows));
    m.rows = static_cast<size_t>(rowsByHeight);
    m.gamesPerPage = m.cols * m.rows;

    // 7) 卡片里的字号跟着卡片宽度走。
    if (m.cardW < kLobbyMinCardW + 20.0f) {
        m.titleFontSize = 13.0f;
        m.tagFontSize = 10.5f;
    } else if (m.cardW < 165.0f) {
        m.titleFontSize = 14.5f;
        m.tagFontSize = 11.0f;
    } else if (m.cardW < 200.0f) {
        m.titleFontSize = 15.5f;
        m.tagFontSize = 11.5f;
    } else {
        m.titleFontSize = 17.5f;
        m.tagFontSize = 12.0f;
    }

    return m;
}

} // namespace levelup::ui
