// 大厅网格自适应布局单测：验证「按尺寸 / 分辨率算列数」与「整行铺满」两条不变式。
//
// 编译（无 Borealis 依赖，纯头文件）：
//   g++ -std=c++20 -I app/src tests/test_lobby_grid_layout.cpp -o /tmp/test_lobby_grid_layout
// 运行：
//   /tmp/test_lobby_grid_layout
//
// 背景（真实反馈）：Y700 二代平板大厅每行只排 2 个游戏、第一个游戏右边一大块空白；
// PC 大屏也只排 5 个。旧实现用 560/760/1080/1500/1850 逻辑宽度断点定列数，
// 且卡宽被 clamp(…, 128, 260) 卡住 —— 宽屏上就会出现「列数偏少 + 行尾留白」。

#include "levelup/ui/lobby_grid_layout.hpp"

#include <cmath>
#include <cstdio>
#include <string>

using levelup::ui::LobbyLayoutInput;
using levelup::ui::LobbyLayoutMetrics;

namespace {

int g_failures = 0;

std::string fmt(const LobbyLayoutMetrics& m) {
    char buf[320];
    std::snprintf(buf,
                  sizeof(buf),
                  "cols=%zu rows=%zu perPage=%zu card=%.1fx%.1f gap=%.0f availW=%.1f "
                  "gridW=%.1f window=%.0fx%.0f content=%.0fx%.0f scale=%.3f cardPhys=%.0f",
                  m.cols,
                  m.rows,
                  m.gamesPerPage,
                  m.cardW,
                  m.cardH,
                  m.colGap,
                  m.availW(),
                  m.gridW,
                  m.physW,
                  m.physH,
                  m.contentW,
                  m.contentH,
                  m.scale,
                  m.cardPhysW());
    return std::string(buf);
}

void expect(bool ok, const std::string& name, const LobbyLayoutMetrics& m, const char* detail) {
    if (!ok) {
        ++g_failures;
        std::printf("[FAIL] %-46s %s\n        %s\n", name.c_str(), detail, fmt(m).c_str());
        return;
    }
    std::printf("[ ok ] %-46s %s\n", name.c_str(), fmt(m).c_str());
}

void expectGrid(const std::string& name, const LobbyLayoutInput& in, size_t minCols,
                size_t maxCols, size_t minRows) {
    const LobbyLayoutMetrics m = levelup::ui::computeLobbyLayoutMetrics(in);

    // 1. 整行必须铺满可用宽度（不留行尾空白）
    expect(m.fillsWidth(), name + " · 铺满一行", m, "gridW 明显小于 availW，行尾会留白");

    // 2. 列数落在期望区间
    expect(m.cols >= minCols && m.cols <= maxCols,
           name + " · 列数",
           m,
           ("期望 " + std::to_string(minCols) + "~" + std::to_string(maxCols) + " 列").c_str());

    // 3. 行数不低于下限（720p 掌机保持 4 行）
    expect(m.rows >= minRows, name + " · 行数", m, "行数低于下限");

    // 4. 每页数量 = 列 × 行
    expect(m.gamesPerPage == m.cols * m.rows,
           name + " · 每页数量",
           m,
           "gamesPerPage != cols*rows");

    // 5. 卡片宽度落在可读区间（列数为 1 的极端窄屏除外）
    const bool widthOk =
        m.cols == 1 ||
        (m.cardW >= levelup::ui::kLobbyMinCardW - 0.5f && m.cardW <= levelup::ui::kLobbyMaxCardW + 0.5f);
    expect(widthOk, name + " · 卡片宽度", m, "卡片宽度超出 [minCardW, maxCardW]");

    // 6. 卡片高度按竖版纵横比换算
    expect(std::fabs(m.cardH - std::round(m.cardW * levelup::ui::kLobbyCardAspect)) < 0.01f,
           name + " · 卡片纵横比",
           m,
           "cardH != cardW * aspect");
}

} // namespace

int main() {
    std::printf("=== 大厅网格自适应布局单测 ===\n");

    // 1) Switch 掌机 720p：必须保持 5 列 × 4 行 = 20 款/页（不改变掌机既有观感）
    {
        LobbyLayoutInput in;
        in.contentW = 1280.0f;
        in.contentH = 720.0f;
        in.windowW = 1280.0f;
        in.windowH = 720.0f;
        in.windowScale = 1.0f;
        const LobbyLayoutMetrics m = levelup::ui::computeLobbyLayoutMetrics(in);
        expect(m.cols == 5, "Switch 掌机 720p · 固定 5 列", m, "掌机列数必须仍是 5");
        expect(m.rows == 4, "Switch 掌机 720p · 固定 4 行", m, "掌机行数必须仍是 4");
        expect(m.gamesPerPage == 20, "Switch 掌机 720p · 20 款/页", m, "每页数量必须仍是 20");
        expectGrid("Switch 掌机 720p", in, 5, 5, 4);
    }

    // 2) Switch 底座 1080p：逻辑尺寸不变，列数必须与掌机一致（只放大不换布局）
    {
        LobbyLayoutInput in;
        in.contentW = 1280.0f;
        in.contentH = 720.0f;
        in.windowW = 1920.0f;
        in.windowH = 1080.0f;
        in.windowScale = 1.5f;
        const LobbyLayoutMetrics m = levelup::ui::computeLobbyLayoutMetrics(in);
        expect(m.cols == 5, "Switch 底座 1080p · 固定 5 列", m, "底座列数必须与掌机一致");
        expectGrid("Switch 底座 1080p", in, 5, 5, 4);
    }

    // 3) 用户实测 PC 窗口 1920x1009（content 1371x720, scale 1.40）：旧版只有 5 列
    {
        LobbyLayoutInput in;
        in.contentW = 1371.0f;
        in.contentH = 720.0f;
        in.windowW = 1920.0f;
        in.windowH = 1009.0f;
        in.windowScale = 1.4013889f;
        expectGrid("PC 1920x1009 窗口", in, 6, 8, 4);
    }

    // 4) PC 最大化 1920x1080（content 1670x940, scale 1.15）：旧版 6 列
    {
        LobbyLayoutInput in;
        in.contentW = 1670.0f;
        in.contentH = 940.0f;
        in.windowW = 1920.0f;
        in.windowH = 1080.0f;
        in.windowScale = 1.15f;
        expectGrid("PC 1920x1080 最大化", in, 7, 9, 4);
    }

    // 5) PC 4K（3840x2160, scale 1.95 -> content 1969x1108）：必须明显多于 5 列
    {
        LobbyLayoutInput in;
        in.contentW = 1969.0f;
        in.contentH = 1108.0f;
        in.windowW = 3840.0f;
        in.windowH = 2160.0f;
        in.windowScale = 1.95f;
        expectGrid("PC 4K 3840x2160", in, 8, 12, 4);
    }

    // 6) Y700 二代横屏（2560x1600）高 DPI 情形：逻辑宽被压到 1280（scale 2.0）。
    //    旧实现 5 列×456 物理像素的巨卡；这里物理像素兜底要把它推到 6 列。
    {
        LobbyLayoutInput in;
        in.contentW = 1280.0f;
        in.contentH = 720.0f;
        in.windowW = 2560.0f;
        in.windowH = 1600.0f;
        in.windowScale = 2.0f;
        const LobbyLayoutMetrics m = levelup::ui::computeLobbyLayoutMetrics(in);
        expect(m.cols >= 6, "Y700 横屏 · 高 DPI 兜底加列", m, "2560 宽屏不应只排 5 张巨卡");
        expect(m.cardPhysW() <= levelup::ui::kLobbyMaxCardPhysW + 8.0f,
               "Y700 横屏 · 卡片物理宽度受限",
               m,
               "卡片物理像素超过上限");
        expectGrid("Y700 二代横屏 2560x1600", in, 6, 8, 4);
    }

    // 7) Y700 横屏另一种尺度（scale 1.49 -> content 1715x1073）：旧实现刚好 6 列
    {
        LobbyLayoutInput in;
        in.contentW = 1715.0f;
        in.contentH = 1073.0f;
        in.windowW = 2560.0f;
        in.windowH = 1600.0f;
        in.windowScale = 1.4925f;
        expectGrid("Y700 二代横屏（scale 1.49）", in, 7, 9, 4);
    }

    // 8) 极窄逻辑宽 + 大物理宽（Android 密度被拉得最狠的情形）：
    //    旧实现只排 2 列，新实现至少 3 列，且仍然铺满。
    {
        LobbyLayoutInput in;
        in.contentW = 559.0f;
        in.contentH = 895.0f;
        in.windowW = 1600.0f;
        in.windowH = 2560.0f;
        in.windowScale = 2.8623f;
        expectGrid("极端高 DPI 竖屏 559x895", in, 3, 4, 4);
    }

    // 9) 平板竖屏（content 1074x1718）：列数别塌成 2 列
    {
        LobbyLayoutInput in;
        in.contentW = 1074.0f;
        in.contentH = 1718.0f;
        in.windowW = 1600.0f;
        in.windowH = 2560.0f;
        in.windowScale = 1.49f;
        expectGrid("平板竖屏 1074x1718", in, 4, 6, 4);
    }

    // 10) 竖屏超高：行数要跟着长，不能永远 4 行
    {
        LobbyLayoutInput in;
        in.contentW = 900.0f;
        in.contentH = 2400.0f;
        in.windowW = 1200.0f;
        in.windowH = 3200.0f;
        in.windowScale = 1.3333f;
        const LobbyLayoutMetrics m = levelup::ui::computeLobbyLayoutMetrics(in);
        expect(m.rows > 4, "超高竖屏 · 行数自适应", m, "超高屏应当多排几行");
        expectGrid("超高竖屏 900x2400", in, 3, 6, 5);
    }

    // 11) 极小屏（480x320）：不许崩、至少要 1 列
    {
        LobbyLayoutInput in;
        in.contentW = 480.0f;
        in.contentH = 320.0f;
        in.windowW = 480.0f;
        in.windowH = 320.0f;
        in.windowScale = 1.0f;
        expectGrid("极小屏 480x320", in, 1, 3, 4);
    }

    // 12) 物理像素未知（老调用方只给逻辑尺寸）：也要正常出数
    {
        LobbyLayoutInput in;
        in.contentW = 1600.0f;
        in.contentH = 900.0f;
        in.windowW = 0.0f;
        in.windowH = 0.0f;
        in.windowScale = 0.0f;
        expectGrid("尺寸未知兜底 1600x900", in, 6, 9, 4);
    }

    // 13) 全尺寸扫描：任意窗口尺寸都不许出现「行尾留白 / 列数 0 / 卡宽跑飞」
    {
        int sweep = 0;
        for (float scale : {1.0f, 1.15f, 1.4f, 1.5f, 1.95f, 2.0f, 2.4f, 2.86f}) {
            for (int physW = 480; physW <= 5120; physW += 160) {
                for (int physH = 320; physH <= 3200; physH += 320) {
                    LobbyLayoutInput in;
                    in.windowW = static_cast<float>(physW);
                    in.windowH = static_cast<float>(physH);
                    in.windowScale = scale;
                    in.contentW = std::ceil(static_cast<float>(physW) / scale);
                    in.contentH = std::ceil(static_cast<float>(physH) / scale);
                    const LobbyLayoutMetrics m = levelup::ui::computeLobbyLayoutMetrics(in);
                    ++sweep;
                    const bool ok = m.fillsWidth() && m.cols >= 1 &&
                                    m.cols <= levelup::ui::kLobbyMaxCols &&
                                    m.rows >= levelup::ui::kLobbyMinRows &&
                                    m.rows <= levelup::ui::kLobbyMaxRows &&
                                    m.gamesPerPage == m.cols * m.rows &&
                                    m.cardW > 0.0f && m.cardH > 0.0f &&
                                    (m.cols == 1 || m.cardW >= levelup::ui::kLobbyMinCardW - 0.5f);
                    if (!ok) {
                        ++g_failures;
                        std::printf("[FAIL] 扫描 %dx%d scale=%.2f -> %s\n",
                                    physW,
                                    physH,
                                    scale,
                                    fmt(m).c_str());
                    }
                }
            }
        }
        std::printf("[ ok ] 全尺寸扫描 %d 组（铺满 / 列数 / 行数 / 卡宽 全部通过）\n", sweep);
    }

    // 14) 桌面 Windows / Linux：auto UI 缩放把逻辑宽压在 ~1280（1080p→1.5x、
    //     1440p→2.0x、4K→2.5x），光看逻辑宽永远是 5 列 → 表现成「整体放大」。
    //     桌面改用更紧的物理卡宽上限（300px）后，列数必须按物理分辨率增长。
    {
        auto desktop = [&](const char* name, float physW, float physH, float scale,
                           size_t minCols, size_t maxCols) {
            LobbyLayoutInput in;
            in.windowW = physW;
            in.windowH = physH;
            in.windowScale = scale;
            in.contentW = std::ceil(physW / scale);
            in.contentH = std::ceil(physH / scale);
            in.maxCardPhysW = levelup::ui::kLobbyDesktopMaxCardPhysW;
            expectGrid(name, in, minCols, maxCols, 4);
        };
        desktop("Windows 1080p (auto 1.5x)", 1920.0f, 1080.0f, 1.5f, 6, 7);
        desktop("Windows 1440p (auto 2.0x)", 2560.0f, 1440.0f, 2.0f, 8, 9);
        desktop("Windows 4K (auto 2.5x)", 3840.0f, 2160.0f, 2.5f, 10, 11);

        // 同一组物理尺寸 + 掌机上限（420px）时仍是 5 列：Switch 底座观感不受影响
        LobbyLayoutInput dock;
        dock.windowW = 1920.0f;
        dock.windowH = 1080.0f;
        dock.windowScale = 1.5f;
        dock.contentW = 1280.0f;
        dock.contentH = 720.0f;
        dock.maxCardPhysW = levelup::ui::kLobbyMaxCardPhysW;
        expectGrid("Switch 底座上限口径 1080p", dock, 5, 5, 4);
    }

    // 15) 分类标签栏横向滚动：小窗口下把选中标签滚到可视区中间
    {
        auto report = [](bool ok, const char* name, float got, float want) {
            if (!ok) {
                ++g_failures;
                std::printf("[FAIL] %-46s got=%.1f want=%.1f\n", name, got, want);
                return;
            }
            std::printf("[ ok ] %-46s offset=%.1f\n", name, got);
        };

        // 640×480：标签条 1200 宽、可视 600 宽（标签放不全）
        //   选中药丸 left=420 w=120 → 中心 480 → 480-300=180，落在 [0,600] 内
        const float small = levelup::ui::computeCategoryStripScrollTarget(420.0f, 120.0f, 600.0f, 1200.0f);
        report(std::fabs(small - 180.0f) < 0.01f, "640x480 · 选中标签居中", small, 180.0f);

        // 选中最左侧标签：偏移夹到下界 0（不会滚出空白）
        const float first = levelup::ui::computeCategoryStripScrollTarget(8.0f, 80.0f, 600.0f, 1200.0f);
        report(std::fabs(first - 0.0f) < 0.01f, "640x480 · 最左标签夹到 0", first, 0.0f);

        // 选中最右侧标签：偏移夹到上界 contentW - viewW
        const float last =
            levelup::ui::computeCategoryStripScrollTarget(1100.0f, 90.0f, 600.0f, 1200.0f);
        report(std::fabs(last - 600.0f) < 0.01f, "640x480 · 最右标签夹到上限", last, 600.0f);

        // 800×600 且内容放得下：不滚动
        const float fit = levelup::ui::computeCategoryStripScrollTarget(300.0f, 90.0f, 800.0f, 780.0f);
        report(std::fabs(fit - 0.0f) < 0.01f, "800x600 · 放得下不滚动", fit, 0.0f);

        // 布局还没跑完（宽度为 0）：返回 0，不能算出 NaN / inf
        const float pending = levelup::ui::computeCategoryStripScrollTarget(0.0f, 0.0f, 0.0f, 0.0f);
        report(pending == 0.0f, "布局未完成 · 安全返回 0", pending, 0.0f);

        // 扫描：任意药丸位置的目标偏移都不许越界 / 出现 NaN
        int scrollSweep = 0;
        bool scrollOk = true;
        for (float viewW : {320.0f, 480.0f, 600.0f, 800.0f, 1280.0f, 1920.0f}) {
            for (float contentW : {200.0f, 600.0f, 1200.0f, 2600.0f, 5000.0f}) {
                for (float left = 0.0f; left <= contentW; left += 25.0f) {
                    const float got = levelup::ui::computeCategoryStripScrollTarget(left, 90.0f, viewW, contentW);
                    ++scrollSweep;
                    const float maxOffset = std::max(0.0f, contentW - viewW);
                    if (!(got >= -0.01f) || got > maxOffset + 0.01f) {
                        scrollOk = false;
                    }
                }
            }
        }
        if (!scrollOk) {
            ++g_failures;
            std::printf("[FAIL] 标签栏滚动偏移扫描：出现越界值\n");
        } else {
            std::printf("[ ok ] 标签栏滚动偏移扫描 %d 组（始终落在 [0, contentW-viewW]）\n", scrollSweep);
        }
    }

    if (g_failures != 0) {
        std::printf("\n结果：%d 项失败\n", g_failures);
        return 1;
    }
    std::printf("\n结果：全部通过\n");
    return 0;
}
