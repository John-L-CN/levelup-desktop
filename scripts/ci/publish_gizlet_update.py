#!/usr/bin/env python3
"""Generate update-gizlet.json for LevelUP's R36S / Gizlet .gzl package.

The in-app updater fetches this manifest via GitHub acceleration mirrors and
downloads the named .gzl from the listed mirrors. The package itself is
published as a GitHub Release asset named
"<id>-<version>-aarch64-unknown-linux-gnu-lite.gzl".

Usage:
    python scripts/ci/publish_gizlet_update.py --tag v0.5.0 \
        --gzl dist-gizlet/io.github.levelup.levelup-0.5.0-aarch64-unknown-linux-gnu-lite.gzl \
        --out update-gizlet.json
"""

from __future__ import annotations

import argparse
import datetime as dt
import hashlib
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TAG_RE = re.compile(r"^v(\d+\.\d+\.\d+(?:-[0-9A-Za-z.-]+)?)$")
GZL_RE = re.compile(r"^io\.github\.levelup\.levelup-(.+)-aarch64-unknown-linux-gnu-lite\.gzl$")


def extract_changelog(tag: str) -> str:
    readme = ROOT / "README.md"
    if not readme.is_file():
        return f"LevelUP {tag}"
    text = readme.read_text(encoding="utf-8")
    pattern = re.compile(rf"^####\s+{re.escape(tag)}\b[^\n]*\n(.*?)(?=^####\s|\Z)", re.M | re.S)
    match = pattern.search(text)
    if not match:
        return f"LevelUP {tag}"
    lines: list[str] = []
    for raw in match.group(1).splitlines():
        line = raw.strip()
        if not line:
            continue
        line = line.replace("**", "").replace("`", "")
        lines.append(line)
        if len(lines) >= 16:
            break
    return "\n".join(lines) if lines else f"LevelUP {tag}"


def build_manifest(tag: str, gzl: Path, repo: str, changelog: str) -> dict:
    m = TAG_RE.fullmatch(tag)
    if not m:
        raise ValueError(f"expected vX.Y.Z tag, got {tag!r}")
    version = m.group(1)
    gzl_name = gzl.name
    name_match = GZL_RE.fullmatch(gzl_name)
    if not name_match or name_match.group(1) != version:
        raise ValueError(f"package name does not match tag {tag}: {gzl_name}")
    raw = gzl.read_bytes()
    sha = hashlib.sha256(raw).hexdigest()
    release_base = f"https://github.com/{repo}/releases/download/{tag}/{gzl_name}"
    mirrors = [
        {
            "name": "GitHub 鍔犻€熻妭鐐?1 (gh-proxy)",
            "url": f"https://gh-proxy.com/{release_base}",
            "encoding": "raw",
            "download_size": len(raw),
        },
        {
            "name": "GitHub 鍔犻€熻妭鐐?2 (ghproxy.net)",
            "url": f"https://ghproxy.net/{release_base}",
            "encoding": "raw",
            "download_size": len(raw),
        },
        {
            "name": "GitHub 鍔犻€熻妭鐐?3 (ghfast.top)",
            "url": f"https://ghfast.top/{release_base}",
            "encoding": "raw",
            "download_size": len(raw),
        },
        {
            "name": "GitHub 瀹樻柟鐩磋繛",
            "url": release_base,
            "encoding": "raw",
            "download_size": len(raw),
        },
    ]
    return {
        "schema_version": 1,
        "version": version,
        "tag": tag,
        "filename": gzl_name,
        "size": len(raw),
        "sha256": sha,
        "published_at": dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "changelog": changelog,
        "mirrors": mirrors,
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--tag", required=True)
    parser.add_argument("--gzl", type=Path, required=True)
    parser.add_argument("--repo", default="John-L-CN/levelup-linux-handheld")
    parser.add_argument("--changelog", default=None)
    parser.add_argument("--out", type=Path, default=ROOT / "update-gizlet.json")
    args = parser.parse_args()
    gzl = args.gzl if args.gzl.is_absolute() else ROOT / args.gzl
    if not gzl.is_file():
        print(f"missing package: {gzl}", file=sys.stderr)
        return 1
    changelog = args.changelog if args.changelog is not None else extract_changelog(args.tag)
    manifest = build_manifest(args.tag, gzl, args.repo, changelog)
    args.out.write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")
    print(f"wrote {args.out}: version={manifest['version']} size={manifest['size']} sha256={manifest['sha256']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
