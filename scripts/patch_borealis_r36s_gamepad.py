#!/usr/bin/env python3
"""Idempotent Borealis SDL-input patch: register R36S gamepads.

On dArkOS/ArkOS the R36S GO-Super Gamepad reports Select/Start as
BTN_TRIGGER_HAPPY (buttons 12/13), D-pad on buttons 8..11, and physical A/B on
buttons 1/0. SDL 2.30's built-in mapping lacks back/start and maps A/B in Xbox
order.

On Gizlet OS the pad is exposed as "r36s_Gamepad" with standard evdev button
indices (back:b8, start:b9, guide:b10, leftstick:b11, rightstick:b12,
dpup:b13, dpdown:b14, dpleft:b15, dpright:b16) and already has a valid SDL
mapping where only A/B are in Xbox order (a:b0, b:b1). Applying the dArkOS
button numbers to r36s_Gamepad scrambled D-pad and Select/Start.

This patch keeps the GO-Super Gamepad mapping for dArkOS/ArkOS, and for
r36s_Gamepad / R36S Gamepad derives from SDL_GameControllerMappingForDeviceIndex
(swapping only a:b0 <-> b:b1) with Gizlet's standard evdev indices as fallback.

Usage:
    patch_borealis_r36s_gamepad.py --selftest
    patch_borealis_r36s_gamepad.py <path to extern/borealis>
"""

from __future__ import annotations

import pathlib
import sys
import tempfile

OLD_SENTINEL = "LEVELUP_R36S_GAMEPAD_PATCH"
SENTINEL = "LEVELUP_R36S_GAMEPAD_PATCH_V2"

ANCHOR = "    SDL_GameControllerUpdate();\n\n#if defined(__SDL3__)\n    int controllersCount = 0;"

PATCH = """    // """ + SENTINEL + """: R36S gamepad mapping (dArkOS GO-Super & Gizlet r36s_Gamepad), before opening controllers.
    SDL_GameControllerUpdate();
#if defined(__linux__) && !defined(__SDL3__)
    {
        static const char* kGoSuperSuffix =
            ",GO-Super Gamepad,a:b1,b:b0,x:b2,y:b3,back:b12,start:b13,guide:b16,"
            "leftshoulder:b4,rightshoulder:b5,lefttrigger:b6,righttrigger:b7,"
            "leftstick:b14,rightstick:b15,dpup:b8,dpdown:b9,dpleft:b10,dpright:b11,"
            "leftx:a0,lefty:a1,rightx:a2,righty:a3,platform:Linux,";
        static const char* kGizletFallbackSuffix =
            ",r36s_Gamepad,a:b1,b:b0,x:b2,y:b3,back:b8,start:b9,guide:b10,"
            "leftshoulder:b4,rightshoulder:b5,lefttrigger:b6,righttrigger:b7,"
            "leftstick:b11,rightstick:b12,dpup:b13,dpdown:b14,dpleft:b15,dpright:b16,"
            "leftx:a0,lefty:a1,rightx:a2,righty:a3,platform:Linux,";

        auto swapAbInSdlMapping = [](const std::string& raw, const std::string& guidText) -> std::string {
            std::vector<std::string> tokens;
            size_t pos = 0;
            while (pos <= raw.size())
            {
                const size_t comma = raw.find(',', pos);
                if (comma == std::string::npos)
                {
                    std::string tok = raw.substr(pos);
                    if (!tok.empty())
                        tokens.push_back(std::move(tok));
                    break;
                }
                std::string tok = raw.substr(pos, comma - pos);
                if (!tok.empty() || tokens.size() < 2)
                    tokens.push_back(std::move(tok));
                pos = comma + 1;
            }
            if (tokens.size() < 3 || tokens[1].empty())
                return {};
            tokens[0] = guidText;

            int idxA0 = -1;
            int idxB1 = -1;
            bool hasPlatform = false;
            for (size_t k = 2; k < tokens.size(); ++k)
            {
                if (tokens[k] == "a:b0")
                    idxA0 = static_cast<int>(k);
                else if (tokens[k] == "b:b1")
                    idxB1 = static_cast<int>(k);
                if (tokens[k].rfind("platform:", 0) == 0)
                    hasPlatform = true;
            }
            if (idxA0 >= 0 && idxB1 >= 0)
            {
                tokens[static_cast<size_t>(idxA0)] = "a:b1";
                tokens[static_cast<size_t>(idxB1)] = "b:b0";
            }
            if (!hasPlatform)
                tokens.emplace_back("platform:Linux");

            std::string result;
            for (const auto& tok : tokens)
            {
                if (!tok.empty())
                {
                    result += tok;
                    result += ',';
                }
            }
            return result;
        };

        const int joystickCount = SDL_NumJoysticks();
        bool addedRuntimeMapping = false;
        for (int i = 0; i < joystickCount; ++i)
        {
            const char* deviceName = SDL_JoystickNameForIndex(i);
            if (!deviceName)
                continue;
            const bool isGoSuper = strstr(deviceName, "GO-Super Gamepad") != nullptr;
            const bool isGizletPad =
                strstr(deviceName, "r36s_Gamepad") != nullptr ||
                strstr(deviceName, "R36S Gamepad") != nullptr;
            if (!isGoSuper && !isGizletPad)
                continue;

            SDL_JoystickGUID deviceGuid = SDL_JoystickGetDeviceGUID(i);
            char guidText[64] = {};
            SDL_JoystickGetGUIDString(deviceGuid, guidText, sizeof(guidText));
            if (!guidText[0])
                continue;

            std::string mapping;
            if (isGoSuper)
            {
                mapping = std::string(guidText) + kGoSuperSuffix;
            }
            else
            {
                char* existing = SDL_GameControllerMappingForDeviceIndex(i);
                if (existing)
                {
                    const std::string existingStr(existing);
                    SDL_free(existing);
                    brls::Logger::info("R36S existing SDL mapping for '{}': {}", deviceName, existingStr);
                    mapping = swapAbInSdlMapping(existingStr, guidText);
                }
                if (mapping.empty())
                {
                    mapping = std::string(guidText) + kGizletFallbackSuffix;
                }
            }

            if (SDL_GameControllerAddMapping(mapping.c_str()) >= 0)
            {
                brls::Logger::info("R36S gamepad mapping registered: {}", mapping);
                addedRuntimeMapping = true;
            }
        }
        if (!addedRuntimeMapping)
        {
            // Known SDL 2.30 GUID for dArkOS GO-Super Gamepad (includes the mapping CRC).
            const std::string knownMapping =
                std::string("1900bb3e4b4800000011000000010000") + kGoSuperSuffix;
            SDL_GameControllerAddMapping(knownMapping.c_str());
        }
    }
#endif

    SDL_GameControllerUpdate();

#if defined(__SDL3__)
    int controllersCount = 0;"""


def apply_patch(text: str) -> tuple[str, str]:
    text = text.replace("\r\n", "\n")
    if SENTINEL in text:
        return text, "already_v2"
    if OLD_SENTINEL in text:
        start = text.find("    // " + OLD_SENTINEL)
        end = text.find(ANCHOR, start)
        if start == -1 or end == -1:
            raise ValueError("v1 patch marker found without expected anchor")
        text = text[:start] + PATCH + text[end + len(ANCHOR) :]
        status = "upgraded_v1"
    else:
        if ANCHOR not in text:
            raise ValueError("anchor not found")
        text = text.replace(ANCHOR, PATCH, 1)
        status = "patched"
    if "#include <cstring>" not in text:
        text = text.replace("#include <algorithm>\n", "#include <algorithm>\n#include <cstring>\n", 1)
    return text, status


def selftest() -> int:
    assert SENTINEL in PATCH
    assert PATCH.startswith("    // " + SENTINEL)
    assert "kGoSuperSuffix" in PATCH
    assert "kGizletFallbackSuffix" in PATCH
    assert "SDL_JoystickGetDeviceGUID" in PATCH
    assert "SDL_GameControllerMappingForDeviceIndex" in PATCH
    assert "a:b1,b:b0" in PATCH
    # Separate layouts: GO-Super (dArkOS) vs Gizlet r36s_Gamepad
    assert "back:b12,start:b13" in PATCH
    assert "dpup:b8,dpdown:b9,dpleft:b10,dpright:b11" in PATCH
    assert "back:b8,start:b9,guide:b10" in PATCH
    assert "dpup:b13,dpdown:b14,dpleft:b15,dpright:b16" in PATCH

    sample_orig = (
        "#include <algorithm>\n\n"
        "void init() {\n"
        + ANCHOR
        + "\n}\n"
    )
    patched, st1 = apply_patch(sample_orig)
    assert st1 == "patched"
    assert SENTINEL in patched
    assert "#include <cstring>" in patched

    again, st2 = apply_patch(patched)
    assert st2 == "already_v2"
    assert again == patched

    sample_v1 = (
        "#include <algorithm>\n#include <cstring>\n\n"
        "void init() {\n"
        f"    // {OLD_SENTINEL}: old\n"
        "    SDL_GameControllerAddMapping(\"old\");\n\n"
        + ANCHOR
        + "\n}\n"
    )
    upgraded, st3 = apply_patch(sample_v1)
    assert st3 == "upgraded_v1"
    assert SENTINEL in upgraded
    assert 'SDL_GameControllerAddMapping("old")' not in upgraded
    assert upgraded.count("SDL_GameControllerUpdate();") == 2

    with tempfile.TemporaryDirectory() as td:
        p = pathlib.Path(td) / "library" / "lib" / "platforms" / "sdl" / "sdl_input.cpp"
        p.parent.mkdir(parents=True)
        p.write_text(sample_v1, encoding="utf-8", newline="\n")
        assert apply_to_file(p) == 0
        assert SENTINEL in p.read_text(encoding="utf-8")
        assert apply_to_file(p) == 0
    return 0


def apply_to_file(path: pathlib.Path) -> int:
    if not path.is_file():
        print(f"not found: {path}", file=sys.stderr)
        return 1
    text = path.read_text(encoding="utf-8")
    try:
        updated, status = apply_patch(text)
    except ValueError as exc:
        print(f"{exc} in {path}", file=sys.stderr)
        return 1
    if status == "already_v2":
        print("sdl_input.cpp already patched (v2)")
        return 0
    path.write_text(updated, encoding="utf-8", newline="\n")
    print(f"sdl_input.cpp {status}")
    return 0


def main() -> int:
    if len(sys.argv) == 2 and sys.argv[1] == "--selftest":
        return selftest()
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    path = pathlib.Path(sys.argv[1]) / "library" / "lib" / "platforms" / "sdl" / "sdl_input.cpp"
    return apply_to_file(path)


if __name__ == "__main__":
    raise SystemExit(main())
