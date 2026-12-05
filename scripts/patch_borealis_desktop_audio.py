#!/usr/bin/env python3
"""Idempotent source hook for extern/borealis Desktop NullAudioPlayer."""

from __future__ import annotations

import pathlib
import sys

SENTINEL = "LEVELUP_DESKTOP_AUDIO_HOOK"

OLD_BLOCK = """// An AudioPlayer that does nothing
class NullAudioPlayer : public AudioPlayer
{
  public:
    bool load(enum Sound sound) override
    {
        return false;
    }

    bool play(enum Sound sound, float pitch) override
    {
        return false;
    }
};"""

NEW_BLOCK = """// """ + SENTINEL + """: routes Desktop Borealis UI sounds to LevelUp feedback engine.
class NullAudioPlayer : public AudioPlayer
{
  public:
    static inline bool (*onLoadHook)(int) = nullptr;
    static inline bool (*onPlayHook)(int, float) = nullptr;

    bool load(enum Sound sound) override
    {
        if (onLoadHook)
            return onLoadHook(static_cast<int>(sound));
        return false;
    }

    bool play(enum Sound sound, float pitch) override
    {
        if (onPlayHook)
            return onPlayHook(static_cast<int>(sound), pitch);
        return false;
    }
};"""


def main() -> int:
    if len(sys.argv) != 2:
        return 0
    path = pathlib.Path(sys.argv[1])
    if not path.is_file():
        print("skipped (missing audio.hpp)")
        return 0
    text = path.read_text(encoding="utf-8")
    if SENTINEL in text:
        print("already patched")
        return 0
    if OLD_BLOCK not in text:
        print("skipped (pattern not found)")
        return 0
    path.write_text(text.replace(OLD_BLOCK, NEW_BLOCK, 1), encoding="utf-8")
    print("patched")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
