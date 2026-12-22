#!/usr/bin/env python3
import glob
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WIN64_SYSROOT = os.environ.get("WIN64_SYSROOT", "/home/niu/win64-sysroot")
BUILD_DIR = os.path.join(ROOT, "build-win64")
OUT_DIR = os.path.join(ROOT, "dist-win64")

SEARCH_DIRS = [
    os.path.join(WIN64_SYSROOT, "ucrt64/bin"),
    *glob.glob("/usr/lib/gcc/x86_64-w64-mingw32/*-posix"),
    "/usr/x86_64-w64-mingw32/lib",
]

SYSTEM_DLLS = {
    "advapi32.dll",
    "avrt.dll",
    "bcrypt.dll",
    "bcryptprimitives.dll",
    "cfgmgr32.dll",
    "comctl32.dll",
    "comdlg32.dll",
    "crypt32.dll",
    "d3d11.dll",
    "d3dcompiler_47.dll",
    "d3d9.dll",
    "dbghelp.dll",
    "dnsapi.dll",
    "dwmapi.dll",
    "dwrite.dll",
    "dxgi.dll",
    "dxva2.dll",
    "evr.dll",
    "gdi32.dll",
    "gdiplus.dll",
    "glu32.dll",
    "hid.dll",
    "imm32.dll",
    "iphlpapi.dll",
    "kernel32.dll",
    "mf.dll",
    "mfplat.dll",
    "mfreadwrite.dll",
    "mfuuid.dll",
    "msimg32.dll",
    "msvcrt.dll",
    "ncrypt.dll",
    "normaliz.dll",
    "ntdll.dll",
    "ole32.dll",
    "oleaut32.dll",
    "opengl32.dll",
    "powrprof.dll",
    "psapi.dll",
    "rpcrt4.dll",
    "secur32.dll",
    "setupapi.dll",
    "shell32.dll",
    "shlwapi.dll",
    "ucrtbase.dll",
    "user32.dll",
    "userenv.dll",
    "usp10.dll",
    "uxtheme.dll",
    "version.dll",
    "winhttp.dll",
    "winmm.dll",
    "wlanapi.dll",
    "wldap32.dll",
    "ws2_32.dll",
    "wsock32.dll",
    "xinput1_4.dll",
    "xinput9_1_0.dll",
}


def is_system_dll(name: str) -> bool:
    low = name.lower()
    if low in SYSTEM_DLLS:
        return True
    if low.startswith("api-ms-win-") or low.startswith("ext-ms-win-"):
        return True
    return False


def find_dll(name: str):
    low = name.lower()
    for d in SEARCH_DIRS:
        if not os.path.isdir(d):
            continue
        p = os.path.join(d, name)
        if os.path.isfile(p):
            return p
        for entry in os.listdir(d):
            if entry.lower() == low:
                return os.path.join(d, entry)
    return None


def get_imports(pe_path: str):
    env = os.environ.copy()
    env["LC_ALL"] = "C"
    out = subprocess.check_output(
        ["x86_64-w64-mingw32-objdump", "-p", pe_path],
        text=True,
        env=env,
        stderr=subprocess.DEVNULL,
    )
    return re.findall(r"DLL Name:\s+(\S+)", out)


def main():
    exe_src = os.path.join(BUILD_DIR, "LevelUP.exe")
    if not os.path.exists(exe_src):
        print(f"Missing {exe_src}", file=sys.stderr)
        sys.exit(1)

    if os.path.exists(OUT_DIR):
        shutil.rmtree(OUT_DIR)
    os.makedirs(OUT_DIR, exist_ok=True)

    exe_dst = os.path.join(OUT_DIR, "LevelUP.exe")
    shutil.copy2(exe_src, exe_dst)
    subprocess.run(["x86_64-w64-mingw32-strip", "--strip-unneeded", exe_dst], check=False)

    shutil.copytree(
        os.path.join(ROOT, "resources"),
        os.path.join(OUT_DIR, "resources"),
    )

    seen = set()
    queue = [exe_dst]
    copied = 0
    while queue:
        cur = queue.pop(0)
        for dll in get_imports(cur):
            low = dll.lower()
            if low in seen or is_system_dll(dll):
                continue
            seen.add(low)
            src = find_dll(dll)
            if not src:
                print(f"WARN: unresolved {dll} (needed by {os.path.basename(cur)})")
                continue
            dst = os.path.join(OUT_DIR, os.path.basename(src))
            shutil.copy2(src, dst)
            copied += 1
            queue.append(dst)

    print(f"Packaged {OUT_DIR} with LevelUP.exe + {copied} DLLs")


if __name__ == "__main__":
    main()
