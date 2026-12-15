#!/usr/bin/env python3
"""Idempotent Borealis SDL-input patch: register the R36S GO-Super Gamepad.

On dArkOS/ArkOS the R36S GO-Super Gamepad reports Select/Start as
BTN_TRIGGER_HAPPY (buttons 12/13) and physical A/B on buttons 1/0. SDL 2.30's
built-in mapping lacks back/start and maps A/B in Xbox order. Gizlet OS exposes
the same hardware as "r36s_Gamepad"; without this mapping SDL falls back to the
Xbox-order A/B layout while X/Y already match, so only A/B look swapped in
streamed games. This patch registers a full mapping at runtime (using the
device's real GUID, which on SDL 2.30 includes a mapping CRC) before any
controller is opened.

Usage:
    patch_borealis_r36s_gamepad.py --selftest
    patch_borealis_r36s_gamepad.py <path to extern/borealis>
"""

from __future__ import annotations

import pathlib
import sys

SENTINEL = "LEVELUP_R36S_GAMEPAD_PATCH"

ANCHOR = "    SDL_GameControllerUpdate();\n\n#if defined(__SDL3__)\n    int controllersCount = 0;"

PATCH = """    // """ + SENTINEL + """: GO-Super Gamepad (R36S) mapping, before any controller opens.
#if defined(__linux__) && !defined(__SDL3__)
    {
        static const char* kR36sSuffix =
            ",GO-Super Gamepad,a:b1,b:b0,x:b2,y:b3,back:b12,start:b13,guide:b16,"
            "leftshoulder:b4,rightshoulder:b5,lefttrigger:b6,righttrigger:b7,"
            "leftstick:b14,rightstick:b15,dpup:b8,dpdown:b9,dpleft:b10,dpright:b11,"
            "leftx:a0,lefty:a1,rightx:a2,righty:a3,platform:Linux,";
        const int joystickCount = SDL_NumJoysticks();
        bool addedRuntimeMapping = false;
        for (int i = 0; i < joystickCount; ++i)
        {
            const char* deviceName = SDL_JoystickNameForIndex(i);
            if (!deviceName ||
                (!strstr(deviceName, "GO-Super Gamepad") &&
                 !strstr(deviceName, "r36s_Gamepad") &&
                 !strstr(deviceName, "R36S Gamepad")))
                continue;
            SDL_JoystickGUID deviceGuid = SDL_JoystickGetDeviceGUID(i);
            char guidText[64] = {};
            SDL_JoystickGetGUIDString(deviceGuid, guidText, sizeof(guidText));
            if (guidText[0])
            {
                const std::string mapping = std::string(guidText) + kR36sSuffix;
                if (SDL_GameControllerAddMapping(mapping.c_str()) >= 0)
                {
                    brls::Logger::info("R36S gamepad mapping registered: {}", mapping);
                    addedRuntimeMapping = true;
                }
            }
        }
        if (!addedRuntimeMapping)
        {
            // Known SDL 2.30 GUID for this pad (includes the mapping CRC).
            const std::string knownMapping =
                std::string("1900bb3e4b4800000011000000010000") + kR36sSuffix;
            SDL_GameControllerAddMapping(knownMapping.c_str());
        }
    }
#endif

    SDL_GameControllerUpdate();

#if defined(__SDL3__)
    int controllersCount = 0;"""


def selftest() -> int:
    assert "SDL_JoystickGetDeviceGUID" in PATCH
    assert "r36s_Gamepad" in PATCH
    assert "a:b1,b:b0" in PATCH
    assert "back:b12,start:b13" in PATCH
    assert SENTINEL in PATCH
    assert PATCH.startswith("    // " + SENTINEL)
    return 0


def main() -> int:
    if len(sys.argv) == 2 and sys.argv[1] == "--selftest":
        return selftest()
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    path = pathlib.Path(sys.argv[1]) / "library" / "lib" / "platforms" / "sdl" / "sdl_input.cpp"
    if not path.is_file():
        print(f"not found: {path}", file=sys.stderr)
        return 1
    text = path.read_text(encoding="utf-8")
    if SENTINEL in text:
        print("sdl_input.cpp already patched")
        return 0
    text = text.replace("\r\n", "\n")
    if ANCHOR not in text:
        print(f"anchor not found in {path}", file=sys.stderr)
        return 1
    text = text.replace(ANCHOR, PATCH, 1)
    if "#include <cstring>" not in text:
        text = text.replace("#include <algorithm>\n", "#include <algorithm>\n#include <cstring>\n", 1)
    path.write_text(text, encoding="utf-8", newline="\n")
    print("sdl_input.cpp patched")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
