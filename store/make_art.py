#!/usr/bin/env python3
"""Generate the Gizlet Store icon and cover for LevelUP.

Run from the repository root: python store/make_art.py
Outputs: store/icon.png (512x512, opaque) and store/cover.jpg (1920x1080).
"""

from __future__ import annotations

import math
import os
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = Path(__file__).resolve().parent.parent
STORE = ROOT / "store"


def load_font(size: int, bold: bool = True) -> ImageFont.FreeTypeFont:
    candidates = [
        r"C:\Windows\Fonts\msyhbd.ttc" if bold else r"C:\Windows\Fonts\msyh.ttc",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/truetype/noto/NotoSansCJK-Bold.ttc",
        "/System/Library/Fonts/PingFang.ttc",
    ]
    for path in candidates:
        if os.path.isfile(path):
            try:
                return ImageFont.truetype(path, size, index=0)
            except Exception:
                continue
    return ImageFont.load_default()


def make_icon() -> None:
    source = Image.open(ROOT / "resources" / "img" / "levelup_icon.jpg").convert("RGB")
    icon = source.resize((512, 512), Image.LANCZOS)
    icon.save(STORE / "icon.png", format="PNG", optimize=True)


def make_cover() -> None:
    w, h = 1920, 1080
    cover = Image.new("RGB", (w, h), (15, 23, 42))
    pixels = cover.load()
    # Vertical navy gradient with a faint lime spotlight from the logo side.
    for y in range(h):
        t = y / (h - 1)
        r = int(11 + 18 * t)
        g = int(17 + 27 * t)
        b = int(32 + 32 * t)
        for x in range(w):
            glow = max(0.0, 1.0 - math.hypot((x - 430) / 760.0, (y - 540) / 620.0))
            pr = min(255, int(r + 42 * glow * glow))
            pg = min(255, int(g + 68 * glow * glow))
            pb = min(255, int(b + 12 * glow * glow))
            pixels[x, y] = (pr, pg, pb)

    draw = ImageDraw.Draw(cover)
    # Ambient lime arcs.
    overlay = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    od = ImageDraw.Draw(overlay)
    for radius, alpha in ((720, 34), (560, 26), (430, 20)):
        od.ellipse((430 - radius, 540 - radius, 430 + radius, 540 + radius),
                   outline=(190, 242, 60, alpha), width=3)
    overlay = overlay.filter(ImageFilter.GaussianBlur(1.2))
    cover = Image.alpha_composite(cover.convert("RGBA"), overlay).convert("RGB")
    draw = ImageDraw.Draw(cover)

    # Logo card with soft shadow.
    logo = Image.open(STORE / "icon.png").convert("RGB").resize((420, 420), Image.LANCZOS)
    shadow = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    sd = ImageDraw.Draw(shadow)
    sd.rounded_rectangle((278, 356, 688, 766), radius=76, fill=(0, 0, 0, 150))
    shadow = shadow.filter(ImageFilter.GaussianBlur(36))
    cover = Image.alpha_composite(cover.convert("RGBA"), shadow).convert("RGB")
    mask = Image.new("L", (420, 420), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, 419, 419), radius=72, fill=255)
    cover.paste(logo, (270, 340), mask)
    draw = ImageDraw.Draw(cover)

    # Brand text.
    title_font = load_font(188, bold=True)
    sub_font = load_font(70, bold=True)
    tag_font = load_font(44, bold=False)
    small_font = load_font(34, bold=True)

    x = 790
    draw.text((x, 300), "LevelUP", font=title_font, fill=(248, 250, 252))
    draw.text((x + 8, 522), "云游戏", font=sub_font, fill=(190, 242, 60))
    draw.text((x + 8, 640), "把云端大作，装进掌机", font=tag_font, fill=(203, 213, 225))
    draw.text((x + 8, 760), "R36S EDITION  ·  720p 串流  ·  手柄直连",
              font=small_font, fill=(148, 163, 184))

    # Bottom-left edition pill.
    pill = (90, 900, 530, 982)
    draw.rounded_rectangle(pill, radius=41, fill=(190, 242, 60))
    draw.text((122, 914), "R36S 专属优化", font=small_font, fill=(15, 23, 42))

    cover.save(STORE / "cover.jpg", format="JPEG", quality=92, optimize=True, progressive=True)


if __name__ == "__main__":
    STORE.mkdir(parents=True, exist_ok=True)
    make_icon()
    make_cover()
    print("store icon + cover generated")
