#!/usr/bin/env python3
"""Regenerate resources/levelup/pinyin_map.txt (CJK char -> pinyin, no tones).

Requires: pip install pypinyin
The table covers CJK Unified Ideographs U+4E00..U+9FFF and is used by
LevelUP's lobby search to match Chinese titles by full pinyin or initials.
"""

from pathlib import Path

from pypinyin import Style, pinyin

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "resources" / "levelup" / "pinyin_map.txt"


def main() -> None:
    lines: list[str] = []
    for cp in range(0x4E00, 0xA000):
        ch = chr(cp)
        readings = pinyin(ch, style=Style.NORMAL, heteronym=False, errors="ignore")
        if not readings or not readings[0]:
            continue
        value = readings[0][0].lower()
        if value and value != ch:
            lines.append(f"{ch}\t{value}\n")
    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_text("".join(lines), encoding="utf-8", newline="\n")
    print(f"wrote {OUT} ({len(lines)} chars, {OUT.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
