#!/usr/bin/env python3
"""Idempotent source fix for extern/borealis' notification toast position.

`brls::NotificationManager` 的构造函数用**硬编码**的 `Application::ORIGINAL_WINDOW_WIDTH`
（1280）算水平偏移：

    this->setTranslationX(Application::ORIGINAL_WINDOW_WIDTH - width);

因此只有逻辑宽度正好 1280（Switch 掌机 720p / 底座 1080p 的 contentWidth 都是 1280）
时，通知胶囊才真的是贴右上角的；一旦 contentWidth ≠ 1280，它就会浮在屏幕中间偏右：

| contentWidth | 旧行为（固定 1280-280） | 期望 |
| --- | --- | --- |
| 1280（Switch 掌机/底座） | 1000（贴边） | 1000 |
| 1371（PC 窗口 1920x1009） | 1000（离右边 371px） | 1091 |
| 1670（PC 1920x1080 最大化） | 1000（离右边 670px） | 1390 |
| 1969（PC 4K） | 1000（离右边 969px） | 1689 |
| 1715（Y700 二代横屏 2560x1600） | 1000（离右边 715px） | 1435 |

症状：大厅里点击底栏「作者信息（B站 牛巨眼）」弹出的通知、收藏/登录/刷新等
`brls::Application::notify(...)` 全部跑到屏幕中间附近。

修法：在 `NotificationManager::notify()` 开头按真实 `contentWidth` 重新贴边，
每次弹通知前刷新（窗口尺寸/分辨率变化后自然跟上），不引入头文件改动。

用法：
    patch_borealis_notification_anchor.py --selftest           # 校验算术（无需 borealis）
    patch_borealis_notification_anchor.py <path>               # path 可以是
                                                               # notification_manager.cpp
                                                               # 或 extern/borealis 目录
                                                               # 或仓库根目录
退出码恒为 0（除非文件读不了）：上游重构不许挡住构建。
"""

from __future__ import annotations

import os
import sys

SENTINEL = "LEVELUP_NOTIFICATION_ANCHOR_FIX"

ANCHOR = (
    "    // " + SENTINEL + ": 通知胶囊贴右上角。\n"
    "    // 上面构造函数用硬编码的 Application::ORIGINAL_WINDOW_WIDTH(1280) 算 X 偏移，\n"
    "    // 只有逻辑宽度正好 1280（Switch 掌机 720p / 底座 1080p）时才真的贴边；PC 放大窗口、\n"
    "    // 4K、高 DPI 平板这些 contentWidth != 1280 的屏幕上，通知会浮到屏幕中间偏右。\n"
    "    // 这里按真实 contentWidth 重新贴边，每次 notify 前刷新，尺寸变化后自然跟上。\n"
    "    if (Application::contentWidth > 100.0f)\n"
    "    {\n"
    "        const float anchorWidth = Application::getStyle().getMetric(\"brls/notification/width\");\n"
    "        const float anchorX     = Application::contentWidth - anchorWidth;\n"
    "        this->setTranslationX(anchorX > 0.0f ? anchorX : 0.0f);\n"
    "    }\n"
)

# 与注入代码等价的算术，供 --selftest 校验（contentWidth -> translationX）
EXPECTED = {
    1280.0: 1000.0,  # Switch 掌机 / 底座：与 Borealis 原行为一致
    1371.0: 1091.0,  # PC 窗口 1920x1009
    1670.0: 1390.0,  # PC 1920x1080 最大化
    1969.0: 1689.0,  # PC 4K
    1715.0: 1435.0,  # Y700 二代横屏
    1074.0: 794.0,   # 平板竖屏
    559.0: 279.0,    # 极端高 DPI 窄逻辑宽
}
NOTIFICATION_WIDTH = 280.0  # brls/notification/width 默认值


def anchor_x(content_width: float, notification_width: float = NOTIFICATION_WIDTH) -> float:
    """与注入 borealis 的代码同构：contentWidth 未知时保持原样，通知比内容区宽则夹到 0。"""
    if not content_width > 100.0:
        return 0.0
    x = content_width - notification_width
    return x if x > 0.0 else 0.0


def selftest() -> int:
    failures = 0
    for cw, want in EXPECTED.items():
        got = anchor_x(cw)
        ok = abs(got - want) < 0.01
        print(f"[{'ok' if ok else 'FAIL'}] contentWidth={cw:>7.0f} -> x={got:>7.1f} (want {want:.1f})")
        if not ok:
            failures += 1
    # 边界：尺寸未知 / 通知比内容区宽
    for cw, want in ((0.0, 0.0), (-10.0, 0.0), (100.0, 0.0), (200.0, 0.0)):
        got = anchor_x(cw)
        ok = abs(got - want) < 0.01
        print(f"[{'ok' if ok else 'FAIL'}] 边界 contentWidth={cw:>6.0f} -> x={got:>6.1f}")
        if not ok:
            failures += 1
    print("selftest: " + ("all passed" if failures == 0 else f"{failures} failed"))
    return failures


def resolve_targets(path: str) -> list[str]:
    """把用户给的路径归一化成 [notification_manager.cpp] 列表（兼容仓库根 / borealis 根）。"""
    path = os.path.abspath(path)
    if os.path.isfile(path):
        return [path]
    candidates = [
        os.path.join(path, "library", "lib", "core", "notification_manager.cpp"),
        os.path.join(path, "borealis", "library", "lib", "core", "notification_manager.cpp"),
        os.path.join(path, "extern", "borealis", "library", "lib", "core", "notification_manager.cpp"),
    ]
    return [c for c in candidates if os.path.isfile(c)]


def patch_one(path: str) -> None:
    try:
        with open(path, "r", encoding="utf-8", newline="") as handle:
            text = handle.read()
    except OSError as exc:
        print(f"skip {path} ({exc})")
        return

    if SENTINEL in text:
        print(f"already patched: {path}")
        return

    signature_crlf = "void NotificationManager::notify(const std::string& text)\r\n{\r\n"
    signature_lf = "void NotificationManager::notify(const std::string& text)\n{\n"
    if signature_crlf in text:
        crlf = True
        signature = signature_crlf
    elif signature_lf in text:
        crlf = False
        signature = signature_lf
    else:
        print(f"pattern not found in {path}, upstream changed - left untouched")
        return

    body = ANCHOR.replace("\n", "\r\n") if crlf else ANCHOR
    text = text.replace(signature, signature + body, 1)

    with open(path, "w", encoding="utf-8", newline="") as handle:
        handle.write(text)

    print(f"patched{'' if not crlf else ' (crlf)'}: {path}")


def main() -> int:
    if len(sys.argv) == 2 and sys.argv[1] == "--selftest":
        return 0 if selftest() == 0 else 1
    if len(sys.argv) != 2:
        print(__doc__)
        return 0

    targets = resolve_targets(sys.argv[1])
    if not targets:
        print(f"notification_manager.cpp not found under {sys.argv[1]} - left untouched")
        return 0
    for target in targets:
        patch_one(target)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
