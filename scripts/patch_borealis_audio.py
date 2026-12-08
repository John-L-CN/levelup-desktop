#!/usr/bin/env python3
"""Idempotent source hooks for extern/borealis Switch UI audio & D-pad handling.

1. `switch_audio.cpp` (`LEVELUP_SWITCH_AUDIO_HOOK`):
   Routes `SwitchAudioPlayer::load()` and `SwitchAudioPlayer::play()` to weak C
   hooks `levelupSwitchAudioLoad(int)` / `levelupSwitchAudioPlay(int, float)`.
   When LevelUp-NX links `app/src/levelup/ui_feedback.cpp`, strong definitions
   override these hooks to play official Switch `qlaunch.bfsar` audio + subtle
   HD rumble via the shared `SwitchAudrenHub`.

2. `application.cpp` (`LEVELUP_DPAD_NO_ERROR_SOUND`):
   On Switch, pressing a D-pad direction sets BOTH `BUTTON_NAV_*` and raw
   `BUTTON_UP`/`DOWN`/`LEFT`/`RIGHT`. Without early-returning on the raw D-pad
   buttons in `Application::onControllerButtonPressed()`, every focus navigation
   also falls through to `SOUND_CLICK_ERROR`.

Usage: patch_borealis_audio.py <path to switch_audio.cpp> <path to application.cpp>
Exit status is always 0 unless CLI args are invalid — the build must not be
blocked by an upstream refactor.
"""

from __future__ import annotations

import sys

AUDIO_SENTINEL = "LEVELUP_SWITCH_AUDIO_HOOK"
DPAD_SENTINEL = "LEVELUP_DPAD_NO_ERROR_SOUND"
REPEAT_ERROR_SENTINEL = "LEVELUP_NO_REPEAT_ERROR_SOUND"

AUDIO_NS_OLD = """#include <borealis/core/logger.hpp>
#include <borealis/platforms/switch/switch_audio.hpp>

namespace brls"""

AUDIO_NS_NEW = """#include <borealis/core/logger.hpp>
#include <borealis/platforms/switch/switch_audio.hpp>

// """ + AUDIO_SENTINEL + """: weak hooks overridden by LevelUp UI feedback engine.
extern "C" {
__attribute__((weak)) bool levelupSwitchAudioLoad(int sound)
{
    (void)sound;
    return false;
}

__attribute__((weak)) bool levelupSwitchAudioPlay(int sound, float pitch)
{
    (void)sound;
    (void)pitch;
    return false;
}
}

namespace brls"""

AUDIO_LOAD_OLD = """bool SwitchAudioPlayer::load(enum Sound sound)
{
    if (!this->init)"""

AUDIO_LOAD_NEW = """bool SwitchAudioPlayer::load(enum Sound sound)
{
    if (levelupSwitchAudioLoad(static_cast<int>(sound)))
        return true;

    if (!this->init)"""

AUDIO_PLAY_OLD = """bool SwitchAudioPlayer::play(enum Sound sound, float pitch)
{
    if (!this->init)"""

AUDIO_PLAY_NEW = """bool SwitchAudioPlayer::play(enum Sound sound, float pitch)
{
    if (levelupSwitchAudioPlay(static_cast<int>(sound), pitch))
        return true;

    if (!this->init)"""

DPAD_OLD = """        case BUTTON_NAV_RIGHT:
            Application::navigate(FocusDirection::RIGHT, repeating);
            return;
        default:
            break;"""

DPAD_NEW = """        case BUTTON_NAV_RIGHT:
            Application::navigate(FocusDirection::RIGHT, repeating);
            return;
        // """ + DPAD_SENTINEL + """: D-pad fires both BUTTON_NAV_* and raw BUTTON_*; ignore raw so nav doesn't trigger SOUND_CLICK_ERROR.
        case BUTTON_DOWN:
        case BUTTON_UP:
        case BUTTON_LEFT:
        case BUTTON_RIGHT:
            return;
        default:
            break;"""

BLOCKED_ERR_OLD = """        if (!muteSounds)
            Application::getAudioPlayer()->play(Sound::SOUND_CLICK_ERROR);"""

BLOCKED_ERR_NEW = """        // """ + REPEAT_ERROR_SENTINEL + """: never spam error sound / UI haptic on held-button auto-repeat
        if (!muteSounds && !repeating)
            Application::getAudioPlayer()->play(Sound::SOUND_CLICK_ERROR);"""

FALLTHROUGH_ERR_OLD = """    // Only play the error sound if no action applied
    Application::getAudioPlayer()->play(SOUND_CLICK_ERROR);"""

FALLTHROUGH_ERR_NEW = """    // Only play the error sound if no action applied (and not auto-repeating a held button)
    // """ + REPEAT_ERROR_SENTINEL + """
    if (!repeating)
        Application::getAudioPlayer()->play(SOUND_CLICK_ERROR);"""


def patch_switch_audio(path: str) -> str:
    try:
        with open(path, "r", encoding="utf-8", newline="") as handle:
            raw = handle.read()
    except OSError as exc:
        return f"switch_audio skipped ({exc})"

    if AUDIO_SENTINEL in raw:
        return "switch_audio already patched"

    crlf = "\r\n" in raw
    norm = raw.replace("\r\n", "\n")

    if AUDIO_NS_OLD not in norm or AUDIO_LOAD_OLD not in norm or AUDIO_PLAY_OLD not in norm:
        return "switch_audio pattern not found, left untouched"

    norm = norm.replace(AUDIO_NS_OLD, AUDIO_NS_NEW, 1)
    norm = norm.replace(AUDIO_LOAD_OLD, AUDIO_LOAD_NEW, 1)
    norm = norm.replace(AUDIO_PLAY_OLD, AUDIO_PLAY_NEW, 1)

    out = norm.replace("\n", "\r\n") if crlf else norm
    with open(path, "w", encoding="utf-8", newline="") as handle:
        handle.write(out)

    return "switch_audio patched" + (" (crlf)" if crlf else "")


def patch_application(path: str) -> str:
    try:
        with open(path, "r", encoding="utf-8", newline="") as handle:
            raw = handle.read()
    except OSError as exc:
        return f"application skipped ({exc})"

    crlf = "\r\n" in raw
    norm = raw.replace("\r\n", "\n")
    notes: list[str] = []
    changed = False

    if DPAD_SENTINEL in norm:
        notes.append("dpad already patched")
    elif DPAD_OLD in norm:
        norm = norm.replace(DPAD_OLD, DPAD_NEW, 1)
        notes.append("dpad patched")
        changed = True
    else:
        notes.append("dpad pattern not found")

    if REPEAT_ERROR_SENTINEL in norm:
        notes.append("repeat-error already patched")
    else:
        sub_changed = False
        if BLOCKED_ERR_OLD in norm:
            norm = norm.replace(BLOCKED_ERR_OLD, BLOCKED_ERR_NEW, 1)
            sub_changed = True
        if FALLTHROUGH_ERR_OLD in norm:
            norm = norm.replace(FALLTHROUGH_ERR_OLD, FALLTHROUGH_ERR_NEW, 1)
            sub_changed = True
        if sub_changed:
            notes.append("repeat-error patched")
            changed = True
        else:
            notes.append("repeat-error pattern not found")

    if changed:
        out = norm.replace("\n", "\r\n") if crlf else norm
        with open(path, "w", encoding="utf-8", newline="") as handle:
            handle.write(out)

    return "application: " + ", ".join(notes) + (" (crlf)" if changed and crlf else "")


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: patch_borealis_audio.py <switch_audio.cpp> <application.cpp>")
        return 0

    msg1 = patch_switch_audio(sys.argv[1])
    msg2 = patch_application(sys.argv[2])
    print(f"{msg1}; {msg2}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
