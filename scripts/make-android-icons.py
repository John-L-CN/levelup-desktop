"""Generate Android launcher icons for LevelUP from resources/img/levelup_icon.jpg.

Replaces the borealis demo icons in app/platforms/android-project/app/src/main/res:
  mipmap-*/ic_launcher.png            legacy square icon
  mipmap-*/ic_launcher_round.png      legacy round icon
  mipmap-*/ic_launcher_foreground.png adaptive foreground (108dp canvas)
  mipmap-*/ic_launcher_background.png adaptive background (solid LevelUP dark)
plus ic_launcher-playstore.png (512px) and the in-app src/main/ic_launcher-playstore.png.

Usage: python scripts/make-android-icons.py
"""
from __future__ import annotations

import os
from PIL import Image

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(REPO, "resources", "img", "levelup_icon.jpg")
RES = os.path.join(REPO, "app", "platforms", "android-project", "app", "src", "main", "res")

# density -> scale factor for legacy icons (48dp / 108dp canvas)
DENSITIES = {
    "mdpi": 1.0,
    "hdpi": 1.5,
    "xhdpi": 2.0,
    "xxhdpi": 3.0,
    "xxxhdpi": 4.0,
}

LEGACY_DP = 48
ADAPTIVE_DP = 108
# The adaptive foreground must keep its artwork inside the middle 66% of the
# canvas; the launcher masks the rest.
FOREGROUND_SAFE_RATIO = 0.46
LEGACY_GLYPH_RATIO = 0.66


def extract_glyph() -> tuple[Image.Image, tuple[int, int, int]]:
    src = Image.open(SRC).convert("RGBA")
    w, h = src.size

    # Sample the dark background just inside the rounded frame.
    background = src.getpixel((w - 30, h // 2))
    bg_rgb = (background[0], background[1], background[2])

    # Drop the outer 10%: it only holds the frame stroke.
    inset = int(min(w, h) * 0.10)
    inner = src.crop((inset, inset, w - inset, h - inset))

    pixels = inner.load()
    iw, ih = inner.size
    # Keep only the green mark: the source also contains a light grey rounded
    # frame whose arcs reach into the centre, so a plain background-colour test
    # leaves four stray slivers.
    for y in range(ih):
        for x in range(iw):
            r, g, b, a = pixels[x, y]
            green = g - max(r, b)
            if green < 18:
                pixels[x, y] = (0, 0, 0, 0)
            elif green < 45:
                pixels[x, y] = (r, g, b, int(a * (green - 18) / 27))

    bbox = inner.getbbox()
    if bbox:
        inner = inner.crop(bbox)
    return inner, bg_rgb


def place_glyph(glyph: Image.Image, canvas_px: int, ratio: float, bg_rgb=None, circle=False) -> Image.Image:
    if bg_rgb is None:
        canvas = Image.new("RGBA", (canvas_px, canvas_px), (0, 0, 0, 0))
    else:
        canvas = Image.new("RGBA", (canvas_px, canvas_px), (bg_rgb[0], bg_rgb[1], bg_rgb[2], 255))

    target = int(canvas_px * ratio)
    gw, gh = glyph.size
    scale = target / max(gw, gh)
    scaled = glyph.resize((max(1, int(gw * scale)), max(1, int(gh * scale))), Image.LANCZOS)
    offset = ((canvas_px - scaled.width) // 2, (canvas_px - scaled.height) // 2)
    canvas.alpha_composite(scaled, offset)

    if circle:
        mask = Image.new("L", (canvas_px, canvas_px), 0)
        from PIL import ImageDraw

        ImageDraw.Draw(mask).ellipse((0, 0, canvas_px - 1, canvas_px - 1), fill=255)
        rounded = Image.new("RGBA", (canvas_px, canvas_px), (0, 0, 0, 0))
        rounded.paste(canvas, (0, 0), mask)
        return rounded
    return canvas


def main() -> None:
    glyph, bg_rgb = extract_glyph()
    print(f"glyph={glyph.size} background=#{bg_rgb[0]:02x}{bg_rgb[1]:02x}{bg_rgb[2]:02x}")

    for density, scale in DENSITIES.items():
        folder = os.path.join(RES, f"mipmap-{density}")
        os.makedirs(folder, exist_ok=True)

        legacy_px = int(LEGACY_DP * scale)
        place_glyph(glyph, legacy_px, LEGACY_GLYPH_RATIO, bg_rgb).convert("RGBA").save(
            os.path.join(folder, "ic_launcher.png"))
        place_glyph(glyph, legacy_px, LEGACY_GLYPH_RATIO, bg_rgb, circle=True).save(
            os.path.join(folder, "ic_launcher_round.png"))

        adaptive_px = int(ADAPTIVE_DP * scale)
        place_glyph(glyph, adaptive_px, FOREGROUND_SAFE_RATIO).save(
            os.path.join(folder, "ic_launcher_foreground.png"))
        Image.new("RGBA", (adaptive_px, adaptive_px),
                  (bg_rgb[0], bg_rgb[1], bg_rgb[2], 255)).save(
            os.path.join(folder, "ic_launcher_background.png"))

        # Remove the old demo icons so the PNGs do not collide.
        for stale in ("ic_launcher.webp", "ic_launcher_round.webp",
                      "ic_launcher_foreground.webp", "ic_launcher_background.webp"):
            stale_path = os.path.join(folder, stale)
            if os.path.exists(stale_path):
                os.remove(stale_path)
        print(f"{density}: legacy={legacy_px}px adaptive={adaptive_px}px")

    store = place_glyph(glyph, 512, 0.70, bg_rgb)
    for path in (
        os.path.join(REPO, "app", "platforms", "android-project", "app", "src", "main",
                     "ic_launcher-playstore.png"),
        os.path.join(RES, "..", "ic_launcher-playstore.png"),
    ):
        store.save(os.path.abspath(path))
    print("playstore: 512px")


if __name__ == "__main__":
    main()
