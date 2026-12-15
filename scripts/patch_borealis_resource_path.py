#!/usr/bin/env python3
"""Idempotent desktop-only Borealis patch: resolve resources at runtime.

Gizlet OS installs packages under /data/device/packages/apps/<id>/ and runs them
from that folder, so the old build-time prefix (/usr/local/share/moonlight-switch)
does not exist there. This patch replaces the compile-time BRLS_RESOURCES string
with `brls::getResourcesPath()`, which checks LEVELUP_RESOURCE_DIR, the working
directory and paths relative to the executable (AppImage, Gizlet package,
Windows bundle and FHS install).

Usage:
    patch_borealis_resource_path.py --selftest
    patch_borealis_resource_path.py <path to extern/borealis>
"""

from __future__ import annotations

import pathlib
import sys

SENTINEL = "LEVELUP_RESOURCE_PATH_PATCH"

ASSETS_HPP_ORIGINAL = """#pragma once

#ifndef BRLS_RESOURCES
#error BRLS_RESOURCES define missing
#endif
#ifdef USE_LIBROMFS
#define BRLS_ASSET(_str) "@res/" _str
#else
#define BRLS_ASSET(_str) BRLS_RESOURCES _str
#endif
"""

ASSETS_HPP_PATCHED = """#pragma once

// """ + SENTINEL + """: desktop builds resolve resources at runtime.
#ifndef BRLS_RESOURCES
#error BRLS_RESOURCES define missing
#endif
#ifdef USE_LIBROMFS
#define BRLS_ASSET(_str) "@res/" _str
#else
#include <string>
namespace brls
{
const std::string& getResourcesPath();
}
#ifdef BRLS_RESOURCES
#undef BRLS_RESOURCES
#endif
#define BRLS_RESOURCES brls::getResourcesPath()
#define BRLS_ASSET(_str) (brls::getResourcesPath() + _str)
#endif
"""

RESOURCE_IMPL = r"""

// LEVELUP_RESOURCE_PATH_PATCH: portable resource root (env -> cwd -> exe-relative).
#if !defined(USE_LIBROMFS)
#include <borealis/core/assets.hpp>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <vector>
#else
#include <limits.h>
#include <unistd.h>
#endif

namespace brls
{
namespace
{
std::string ensureTrailingSlash(std::string path)
{
    if (path.empty())
        return "./";
    for (char& ch : path)
    {
        if (ch == '\\')
            ch = '/';
    }
    if (path.back() != '/')
        path.push_back('/');
    return path;
}

bool looksLikeResourcesDir(const std::filesystem::path& dir)
{
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec))
        return false;
    return std::filesystem::is_directory(dir / "i18n", ec) ||
           std::filesystem::is_directory(dir / "xml", ec) ||
           std::filesystem::is_regular_file(dir / "levelup" / "games_library.json", ec);
}

std::filesystem::path executablePath()
{
#if defined(_WIN32)
    std::vector<char> buffer(MAX_PATH);
    for (;;)
    {
        const DWORD length = GetModuleFileNameA(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0)
            return {};
        if (length + 1 < buffer.size())
            return std::filesystem::path(std::string(buffer.data(), length));
        buffer.resize(buffer.size() * 2);
    }
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> buffer(size + 1, '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) != 0)
        return {};
    std::error_code ec;
    auto resolved = std::filesystem::weakly_canonical(buffer.data(), ec);
    return ec ? std::filesystem::path(buffer.data()) : resolved;
#else
    char buffer[PATH_MAX];
    const ssize_t length = readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (length <= 0)
        return {};
    buffer[length] = '\0';
    return std::filesystem::path(buffer);
#endif
}
} // namespace

const std::string& getResourcesPath()
{
    static const std::string root = []() {
        std::error_code ec;
        if (const char* env = std::getenv("LEVELUP_RESOURCE_DIR"); env && env[0] != '\0')
            return ensureTrailingSlash(std::string(env));

        std::vector<std::filesystem::path> candidates;
        const auto cwd = std::filesystem::current_path(ec);
        if (!ec)
            candidates.emplace_back(cwd / "resources");

        const auto exe = executablePath();
        if (!exe.empty())
        {
            const auto binDir = exe.parent_path();
            const auto appRoot = binDir.parent_path();
            candidates.emplace_back(appRoot / "resources");
            candidates.emplace_back(binDir / "resources");
            candidates.emplace_back(appRoot / "share" / "LevelUP" / "resources");
            candidates.emplace_back(appRoot / "share" / "moonlight-switch" / "resources");
            candidates.emplace_back(appRoot / "Resources" / "resources");
        }

        for (const auto& candidate : candidates)
        {
            if (looksLikeResourcesDir(candidate))
                return ensureTrailingSlash(candidate.lexically_normal().string());
        }
        if (!ec && looksLikeResourcesDir(cwd / "resources"))
            return ensureTrailingSlash((cwd / "resources").lexically_normal().string());
        return std::string("./resources/");
    }();
    return root;
}
} // namespace brls
#endif
"""

GLFW_OLD = '    const char* icon_path = BRLS_ASSET("icon/icon.png");'
GLFW_NEW = (
    '    const std::string icon_path_storage = BRLS_ASSET("icon/icon.png");\n'
    '    const char* icon_path = icon_path_storage.c_str();'
)


def selftest() -> int:
    assert "BRLS_RESOURCES _str" in ASSETS_HPP_ORIGINAL
    assert "getResourcesPath" in ASSETS_HPP_PATCHED
    assert "LEVELUP_RESOURCE_DIR" in RESOURCE_IMPL
    assert SENTINEL in RESOURCE_IMPL
    return 0


def patch_assets(borealis_lib: pathlib.Path) -> str:
    path = borealis_lib / "include" / "borealis" / "core" / "assets.hpp"
    if not path.is_file():
        raise RuntimeError(f"assets.hpp not found: {path}")
    text = path.read_text(encoding="utf-8")
    if SENTINEL in text:
        return "assets.hpp already patched"
    # Normalise CRLF checkouts for a stable anchor, then write LF.
    normalised = text.replace("\r\n", "\n")
    if ASSETS_HPP_ORIGINAL not in normalised:
        raise RuntimeError(f"unexpected assets.hpp content: {path}")
    path.write_text(normalised.replace(ASSETS_HPP_ORIGINAL, ASSETS_HPP_PATCHED, 1), encoding="utf-8", newline="\n")
    return "assets.hpp patched"


def patch_application(borealis_lib: pathlib.Path) -> str:
    path = borealis_lib / "lib" / "core" / "application.cpp"
    if not path.is_file():
        raise RuntimeError(f"application.cpp not found: {path}")
    text = path.read_text(encoding="utf-8")
    if SENTINEL in text:
        return "application.cpp already patched"
    path.write_text(text + RESOURCE_IMPL, encoding="utf-8", newline="\n")
    return "application.cpp patched"


def patch_glfw(borealis_lib: pathlib.Path) -> str:
    path = borealis_lib / "lib" / "platforms" / "glfw" / "glfw_video.cpp"
    if not path.is_file():
        return "glfw_video.cpp not present"
    text = path.read_text(encoding="utf-8")
    if GLFW_OLD not in text or "icon_path_storage" in text:
        return "glfw_video.cpp already compatible"
    path.write_text(text.replace(GLFW_OLD, GLFW_NEW, 1), encoding="utf-8", newline="\n")
    return "glfw_video.cpp patched"


def main() -> int:
    if len(sys.argv) == 2 and sys.argv[1] == "--selftest":
        return selftest()
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    borealis = pathlib.Path(sys.argv[1])
    lib = borealis / "library"
    if not lib.is_dir():
        print(f"not a borealis checkout: {borealis}", file=sys.stderr)
        return 1
    results = [patch_assets(lib), patch_application(lib), patch_glfw(lib)]
    print("; ".join(results))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
