#!/usr/bin/env python3
"""Publish a LevelUp-NX release carrying `LevelUp-NX-vX.Y.Z.nro` and `.nro.zst`.

Why this exists: the release page of this fork once carried the upstream
Moonlight-Switch "All Builds" set (Android / iOS / Linux / macOS / PSVita /
SteamOS / Switch2 / Windows, ~860 MB per release). None of those binaries are
built from this tree, so they were removed. This script keeps it that way:

  * creates (or reuses) the release for a `vX.Y.Z` tag,
  * deletes every asset of that release,
  * uploads the freshly built nro as `LevelUp-NX-vX.Y.Z.nro` (for manual install),
  * compresses and uploads `LevelUp-NX-vX.Y.Z.nro.zst` (for OTA mirrors),
  * verifies the release ends up with exactly those two assets.

The token comes from the git credential manager (Git Credential Manager), so no
PAT is ever written to disk. Network goes through HTTPS_PROXY when set; the
local Clash proxy below is only a convenience default for this machine.

Usage:
    python scripts/ci/publish_release.py --tag v0.2.0            # dry run
    python scripts/ci/publish_release.py --tag v0.2.0 --apply    # publish
"""

import argparse
import json
import os
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

from collect_release import TAG_PATTERN, asset_name
from publish_update import compress_zstd

DEFAULT_REPO = "John-L-CN/levelup-switch"
DEFAULT_PROXY = "http://127.0.0.1:7896"
RETRIES = 4

DEFAULT_NOTES = """## LevelUp-NX {tag}（Nintendo Switch 1 原生客户端）

### 安装
1. 下载 `{asset}`
2. 放到 SD 卡：`sdmc:/switch/LevelUp-NX/{asset}`（文件名带版本号，方便回滚）
3. 按住 `R` 打开任意已安装游戏进入 hbmenu（全内存模式），再启动本程序

> Release 仅提供当前版本安装包：`{asset}`（手工下载直用）与 `{zst_asset}`（端内 OTA 压缩加速包）。
"""


def compressed_asset_name(tag: str) -> str:
    return f"{asset_name(tag)}.zst"


def github_token() -> str:
    proc = subprocess.Popen(
        ["git", "credential", "fill"],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    out, _ = proc.communicate("protocol=https\nhost=github.com\n\n")
    for line in out.splitlines():
        if line.startswith("password="):
            return line.split("=", 1)[1]
    raise RuntimeError("git credential manager has no GitHub credential")


class Api:
    def __init__(self, repo: str, token: str):
        proxy = os.environ.get("HTTPS_PROXY") or os.environ.get("https_proxy") or DEFAULT_PROXY
        handlers = []
        if proxy:
            handlers.append(urllib.request.ProxyHandler({"http": proxy, "https": proxy}))
        self.opener = urllib.request.build_opener(*handlers)
        self.repo = repo
        self.token = token

    def request(self, method: str, path: str, payload=None, raw=None, ctype=None):
        url = path if path.startswith("https://") else "https://api.github.com" + path
        headers = {
            "Authorization": f"Bearer {self.token}",
            "Accept": "application/vnd.github+json",
            "User-Agent": "levelup-nx-publish",
        }
        data = raw
        if payload is not None:
            data = json.dumps(payload).encode("utf-8")
            headers["Content-Type"] = "application/json"
        if ctype:
            headers["Content-Type"] = ctype
        last = None
        for attempt in range(RETRIES):
            req = urllib.request.Request(url, data=data, headers=headers, method=method)
            try:
                with self.opener.open(req, timeout=180) as resp:
                    body = resp.read().decode("utf-8", "replace")
                    return resp.status, (json.loads(body) if body.strip() else None)
            except urllib.error.HTTPError as exc:
                if exc.code in (401, 403, 404, 422):
                    detail = exc.read().decode("utf-8", "replace")[:400]
                    raise RuntimeError(f"{method} {url} -> HTTP {exc.code}: {detail}") from None
                last = exc
            except (urllib.error.URLError, TimeoutError, ConnectionError) as exc:
                last = exc
            time.sleep(1.5 * (attempt + 1))
        raise RuntimeError(f"{method} {url} failed after {RETRIES} attempts: {last}")


def resolve_nro(explicit, tag=None, root: Path = Path(".")):
    if explicit is not None:
        return explicit
    if tag:
        dist_cand = root / "dist" / asset_name(tag)
        if dist_cand.is_file():
            return dist_cand
    candidates = sorted(
        (root / "build" / "switch").glob("LevelUp-NX*.nro"),
        key=lambda path: path.stat().st_mtime,
    )
    return candidates[-1] if candidates else (root / "build" / "switch" / "LevelUp-NX.nro")


def sync_release_assets(api, repo: str, release: dict, assets: list[tuple[str, bytes]]) -> list[str]:
    """Replace all assets on `release` with `assets` and verify the final asset list."""
    _, current = api.request("GET", f"/repos/{repo}/releases/{release['id']}")
    for old in current.get("assets", []):
        status, _ = api.request("DELETE", f"/repos/{repo}/releases/assets/{old['id']}")
        print(f"  removed {old['name']} (HTTP {status})")

    upload_base = release["upload_url"].split("{")[0]
    for name, payload in assets:
        encoded_name = urllib.parse.quote(name, safe="")
        status, info = api.request(
            "POST",
            f"{upload_base}?name={encoded_name}",
            raw=payload,
            ctype="application/octet-stream",
        )
        print(f"uploaded {name} ({len(payload):,} bytes, HTTP {status}, id={info['id']})")

    _, final = api.request("GET", f"/repos/{repo}/releases/{release['id']}")
    names = sorted(a["name"] for a in final.get("assets", []))
    expected = sorted(name for name, _ in assets)
    print(f"release {release.get('tag_name', '')} assets: {names}")
    if names != expected:
        raise RuntimeError(f"expected exactly {expected}, got {names}")
    return names


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tag", required=True, help="vX.Y.Z")
    parser.add_argument(
        "--nro",
        type=Path,
        help="Switch build to publish (default: newest build/switch/LevelUp-NX*.nro)",
    )
    parser.add_argument("--repo", default=DEFAULT_REPO)
    parser.add_argument("--notes", type=Path, help="markdown file for the release notes")
    parser.add_argument(
        "--prerelease",
        action="store_true",
        help="mark the release as a pre-release (experimental build)",
    )
    parser.add_argument("--apply", action="store_true", help="actually touch GitHub")
    args = parser.parse_args()

    if not TAG_PATTERN.fullmatch(args.tag):
        print(f"error: expected vX.Y.Z tag, got {args.tag!r}", file=sys.stderr)
        return 1

    nro = resolve_nro(args.nro, tag=args.tag)
    if not nro.is_file():
        print(f"error: {nro} not found (build it first)", file=sys.stderr)
        return 1

    data = nro.read_bytes()
    zst_data = compress_zstd(data, level=19)
    asset = asset_name(args.tag)
    zst_asset = compressed_asset_name(args.tag)
    body = (
        args.notes.read_text(encoding="utf-8")
        if args.notes
        else DEFAULT_NOTES.format(tag=args.tag, asset=asset, zst_asset=zst_asset)
    )

    if not args.apply:
        print(f"[dry-run] release {args.tag} on {args.repo}")
        print(f"[dry-run] release will contain exactly {[asset, zst_asset]}")
        print(f"[dry-run] upload {nro} ({len(data):,} bytes) as '{asset}'")
        print(f"[dry-run] upload zstd-19 ({len(zst_data):,} bytes) as '{zst_asset}'")
        return 0

    api = Api(args.repo, github_token())

    release = None
    try:
        _, release = api.request("GET", f"/repos/{args.repo}/releases/tags/{args.tag}")
    except RuntimeError as exc:
        if "404" not in str(exc):
            raise
    if release:
        print(f"reusing release {args.tag} (id={release['id']})")
        api.request(
            "PATCH",
            f"/repos/{args.repo}/releases/{release['id']}",
            payload={
                "name": f"LevelUp-NX {args.tag}",
                "body": body,
                "draft": False,
                "prerelease": bool(args.prerelease),
            },
        )
    else:
        print(f"creating release {args.tag}")
        _, release = api.request(
            "POST",
            f"/repos/{args.repo}/releases",
            payload={
                "tag_name": args.tag,
                "target_commitish": "main",
                "name": f"LevelUp-NX {args.tag}",
                "body": body,
                "draft": False,
                "prerelease": bool(args.prerelease),
            },
        )

    try:
        sync_release_assets(api, args.repo, release, [(asset, data), (zst_asset, zst_data)])
    except RuntimeError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    print(f"done: https://github.com/{args.repo}/releases/tag/{args.tag}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
