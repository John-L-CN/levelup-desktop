#!/usr/bin/env python3
"""Publish LevelUp-NX compressed updates and update.json to Cloudflare Pages or R2.

Supports both Cloudflare Pages (default, zero-setup free CDN, <=25 MiB per file)
and Cloudflare R2 (APAC bucket + custom domain, 10 GB free storage + zero egress).
Secrets are read from environment variables or a gitignored `.env.cloudflare` file.

Examples:
    python scripts/ci/publish_update.py --tag v0.3.4 --nro dist/LevelUp-NX-v0.3.4.nro --setup --apply --write-repo-manifest
    python scripts/ci/publish_update.py --tag v0.3.5 --target r2 --setup --apply
"""

from __future__ import annotations

import argparse
import datetime as dt
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

from collect_release import asset_name

DEFAULT_REPO = "John-L-CN/levelup-switch"
DEFAULT_PROJECT = "levelup-nx-updates"
DEFAULT_BUCKET = "levelup-nx-updates"
DEFAULT_DOMAIN = "levelup.niujuyan.de5.net"
TAG_PATTERN = re.compile(r"v([0-9]+\.[0-9]+\.[0-9]+)")


def load_dotenv_file(path: Path) -> dict[str, str]:
    values: dict[str, str] = {}
    if not path.is_file():
        return values
    for raw_line in path.read_text(encoding="utf-8").splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        k, v = line.split("=", 1)
        k = k.strip()
        v = v.strip().strip('"').strip("'")
        if k:
            values[k] = v
    return values


def resolve_cf_config(repo_root: Path) -> dict[str, str]:
    dotenv = load_dotenv_file(repo_root / ".env.cloudflare")
    merged = dict(dotenv)
    for key in (
        "CLOUDFLARE_API_TOKEN",
        "CLOUDFLARE_ACCOUNT_ID",
        "CLOUDFLARE_ZONE_ID",
        "CLOUDFLARE_PAGES_PROJECT",
        "CLOUDFLARE_R2_BUCKET",
        "CLOUDFLARE_CUSTOM_DOMAIN",
        "CLOUDFLARE_TARGET",
    ):
        if os.environ.get(key):
            merged[key] = os.environ[key]
    return merged


def compress_zstd(raw_bytes: bytes, level: int = 19) -> bytes:
    try:
        from compression import zstd  # Python 3.14+

        return zstd.compress(raw_bytes, level=level)
    except ImportError:
        pass
    try:
        import zstandard  # type: ignore

        cctx = zstandard.ZstdCompressor(level=level)
        return cctx.compress(raw_bytes)
    except ImportError:
        pass
    zstd_bin = shutil.which("zstd")
    if zstd_bin:
        proc = subprocess.run(
            [zstd_bin, f"-{level}", "-q", "-c", "-"],
            input=raw_bytes,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=True,
        )
        return proc.stdout
    raise RuntimeError(
        "No zstd compressor available (need Python 3.14 compression.zstd, zstandard package, or zstd CLI)"
    )


def extract_readme_changelog(readme_path: Path, tag: str) -> str:
    if not readme_path.is_file():
        return f"LevelUp-NX {tag}"
    text = readme_path.read_text(encoding="utf-8")
    pattern = re.compile(rf"^####\s+{re.escape(tag)}\b[^\n]*\n(.*?)(?=^####\s+v|\Z)", re.M | re.S)
    m = pattern.search(text)
    if not m:
        return f"LevelUp-NX {tag}"
    lines = []
    for raw in m.group(1).splitlines():
        s = raw.strip()
        if not s:
            continue
        # Strip simple markdown formatting for compact Switch modal display
        s = s.replace("**", "").replace("`", "")
        lines.append(s)
        if len(lines) >= 8:
            break
    return "\n".join(lines) if lines else f"LevelUp-NX {tag}"


def build_manifest(
    *,
    tag: str,
    raw_bytes: bytes,
    compressed_bytes: bytes,
    compressed_ext: str,
    domain: str,
    repo: str,
    changelog: str,
    extra_mirrors: list[dict[str, object]] | None = None,
) -> dict[str, object]:
    m = TAG_PATTERN.fullmatch(tag)
    if not m:
        raise ValueError(f"Expected vX.Y.Z tag, got {tag!r}")
    version = m.group(1)
    filename = asset_name(tag)
    raw_sha256 = hashlib.sha256(raw_bytes).hexdigest()
    compressed_encoding = "zstd" if compressed_ext == ".zst" else "gzip"
    compressed_name = f"{filename}{compressed_ext}"
    primary_url = f"https://{domain}/releases/{tag}/{compressed_name}"
    gh_compressed_url = f"https://github.com/{repo}/releases/download/{tag}/{compressed_name}"

    mirrors: list[dict[str, object]] = [
        {
            "name": "Cloudflare CDN (主节点 · 压缩)",
            "url": primary_url,
            "encoding": compressed_encoding,
            "download_size": len(compressed_bytes),
        },
        {
            "name": "GitHub 加速节点 1 (gh-proxy · 压缩)",
            "url": f"https://gh-proxy.com/{gh_compressed_url}",
            "encoding": compressed_encoding,
            "download_size": len(compressed_bytes),
        },
        {
            "name": "GitHub 加速节点 2 (ghproxy.net · 压缩)",
            "url": f"https://ghproxy.net/{gh_compressed_url}",
            "encoding": compressed_encoding,
            "download_size": len(compressed_bytes),
        },
        {
            "name": "GitHub 官方直连 (压缩)",
            "url": gh_compressed_url,
            "encoding": compressed_encoding,
            "download_size": len(compressed_bytes),
        },
    ]
    if extra_mirrors:
        mirrors.extend(extra_mirrors)

    return {
        "schema_version": 1,
        "version": version,
        "tag": tag,
        "filename": filename,
        "size": len(raw_bytes),
        "sha256": raw_sha256,
        "published_at": dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "changelog": changelog,
        "mirrors": mirrors,
    }


class CfApi:
    def __init__(self, token: str):
        self.token = token

    def request(
        self,
        method: str,
        path: str,
        payload: object | None = None,
        raw: bytes | None = None,
        extra_headers: dict[str, str] | None = None,
    ) -> tuple[int, dict]:
        url = "https://api.cloudflare.com/client/v4" + path
        headers = {
            "Authorization": f"Bearer {self.token}",
            "User-Agent": "levelup-nx-publish/1.0",
        }
        data = raw
        if payload is not None:
            data = json.dumps(payload).encode("utf-8")
            headers["Content-Type"] = "application/json"
        if extra_headers:
            headers.update(extra_headers)
        req = urllib.request.Request(url, data=data, headers=headers, method=method)
        try:
            with urllib.request.urlopen(req, timeout=60) as resp:
                body = resp.read().decode("utf-8", "replace")
                return resp.status, (json.loads(body) if body.strip() else {})
        except urllib.error.HTTPError as exc:
            body = exc.read().decode("utf-8", "replace")
            try:
                parsed = json.loads(body)
            except Exception:
                parsed = {"raw": body[:400]}
            raise CfHttpError(exc.code, method, path, parsed) from None


class CfHttpError(RuntimeError):
    def __init__(self, status: int, method: str, path: str, body: dict):
        self.status = status
        self.method = method
        self.path = path
        self.body = body
        super().__init__(f"{method} {path} -> HTTP {status}: {json.dumps(body, ensure_ascii=False)[:400]}")


def ensure_cache_rules(cf: CfApi, zone_id: str, domain: str) -> None:
    path = f"/zones/{zone_id}/rulesets/phases/http_request_cache_settings/entrypoint"
    existing_rules: list[dict] = []
    try:
        _, res = cf.request("GET", path)
        existing_rules = res.get("result", {}).get("rules", []) or []
    except CfHttpError as exc:
        if exc.status != 404:
            raise

    kept_rules = []
    for r in existing_rules:
        expr = r.get("expression", "")
        desc = r.get("description", "")
        if domain in expr or desc.startswith("LevelUp-NX "):
            continue
        cleaned = {
            "action": r["action"],
            "expression": r["expression"],
            "description": r.get("description", ""),
            "enabled": r.get("enabled", True),
        }
        if "action_parameters" in r:
            cleaned["action_parameters"] = r["action_parameters"]
        kept_rules.append(cleaned)

    levelup_rules = [
        {
            "description": "LevelUp-NX binary artifacts cache (edge 30d)",
            "expression": (
                f'http.host eq "{domain}" and '
                '(ends_with(http.request.uri.path, ".nro") or '
                'ends_with(http.request.uri.path, ".nro.zst") or '
                'ends_with(http.request.uri.path, ".nro.gz"))'
            ),
            "action": "set_cache_settings",
            "action_parameters": {
                "cache": True,
                "edge_ttl": {"mode": "override_origin", "default": 2592000},
                "browser_ttl": {"mode": "override_origin", "default": 86400},
            },
            "enabled": True,
        },
        {
            "description": "LevelUp-NX update.json cache (edge 1h)",
            "expression": f'http.host eq "{domain}" and http.request.uri.path eq "/update.json"',
            "action": "set_cache_settings",
            "action_parameters": {
                "cache": True,
                "edge_ttl": {"mode": "override_origin", "default": 3600},
                "browser_ttl": {"mode": "override_origin", "default": 300},
            },
            "enabled": True,
        },
    ]

    payload = {
        "description": "LevelUp-NX cache rules",
        "rules": kept_rules + levelup_rules,
    }
    _, out = cf.request("PUT", path, payload=payload)
    rules_count = len(out.get("result", {}).get("rules", []))
    print(f"[CF] Cache Rules configured on zone {zone_id} ({rules_count} total rules in phase)")


def setup_pages(cf: CfApi, account_id: str, zone_id: str, project: str, domain: str) -> None:
    proj_path = f"/accounts/{account_id}/pages/projects/{project}"
    try:
        cf.request("GET", proj_path)
        print(f"[CF] Pages project exists: {project}")
    except CfHttpError as exc:
        if exc.status != 404:
            raise
        cf.request(
            "POST",
            f"/accounts/{account_id}/pages/projects",
            payload={"name": project, "production_branch": "main"},
        )
        print(f"[CF] Created Pages project: {project}")

    dom_path = f"{proj_path}/domains/{domain}"
    need_retry = False
    try:
        _, dom_res = cf.request("GET", dom_path)
        dom_status = dom_res.get("result", {}).get("status")
        print(f"[CF] Pages custom domain exists: {domain} (status={dom_status})")
        if dom_status == "error":
            need_retry = True
    except CfHttpError as exc:
        if exc.status != 404:
            raise
        _, dom_res = cf.request("POST", f"{proj_path}/domains", payload={"name": domain})
        print(f"[CF] Attached Pages custom domain: {domain} (status={dom_res.get('result', {}).get('status')})")

    target_cname = f"{project}.pages.dev"
    _, dns_res = cf.request("GET", f"/zones/{zone_id}/dns_records?name={urllib.parse.quote(domain)}")
    records = dns_res.get("result", []) or []
    matched = [r for r in records if r.get("type") == "CNAME" and r.get("content") == target_cname]
    for r in records:
        if r not in matched:
            cf.request("DELETE", f"/zones/{zone_id}/dns_records/{r['id']}")
            print(f"[CF] Removed conflicting DNS record: {r['type']} {r['name']} -> {r['content']}")
    if not matched:
        cf.request(
            "POST",
            f"/zones/{zone_id}/dns_records",
            payload={
                "type": "CNAME",
                "name": domain,
                "content": target_cname,
                "ttl": 1,
                "proxied": True,
                "comment": "LevelUp-NX OTA update CDN (Cloudflare Pages)",
            },
        )
        print(f"[CF] Created proxied CNAME: {domain} -> {target_cname}")
    else:
        rec = matched[0]
        if not rec.get("proxied"):
            cf.request(
                "PUT",
                f"/zones/{zone_id}/dns_records/{rec['id']}",
                payload={
                    "type": "CNAME",
                    "name": domain,
                    "content": target_cname,
                    "ttl": 1,
                    "proxied": True,
                    "comment": "LevelUp-NX OTA update CDN (Cloudflare Pages)",
                },
            )
            print(f"[CF] Updated CNAME proxied=True: {domain} -> {target_cname}")
        else:
            print(f"[CF] DNS CNAME already configured: {domain} -> {target_cname}")

    if need_retry:
        try:
            _, retried = cf.request("PATCH", dom_path, payload={})
            print(f"[CF] Retried Pages custom domain validation: status={retried.get('result', {}).get('status')}")
        except CfHttpError:
            cf.request("DELETE", dom_path)
            _, recreated = cf.request("POST", f"{proj_path}/domains", payload={"name": domain})
            print(f"[CF] Recreated Pages custom domain: status={recreated.get('result', {}).get('status')}")

    ensure_cache_rules(cf, zone_id, domain)


def setup_r2(cf: CfApi, account_id: str, zone_id: str, bucket: str, domain: str, pages_project: str) -> None:
    try:
        cf.request("GET", f"/accounts/{account_id}/r2/buckets/{bucket}")
        print(f"[CF] R2 bucket exists: {bucket}")
    except CfHttpError as exc:
        if exc.status != 404:
            raise
        cf.request(
            "POST",
            f"/accounts/{account_id}/r2/buckets",
            payload={"name": bucket, "locationHint": "apac"},
        )
        print(f"[CF] Created R2 bucket in APAC: {bucket}")

    # Remove Pages domain binding & CNAME if migrating from Pages to R2 on the same hostname
    try:
        cf.request("GET", f"/accounts/{account_id}/pages/projects/{pages_project}/domains/{domain}")
        cf.request("DELETE", f"/accounts/{account_id}/pages/projects/{pages_project}/domains/{domain}")
        print(f"[CF] Detached {domain} from Pages project {pages_project}")
    except CfHttpError:
        pass

    _, dns_res = cf.request("GET", f"/zones/{zone_id}/dns_records?name={urllib.parse.quote(domain)}")
    for r in dns_res.get("result", []) or []:
        if r.get("type") == "CNAME" and r.get("content", "").endswith(".pages.dev"):
            cf.request("DELETE", f"/zones/{zone_id}/dns_records/{r['id']}")
            print(f"[CF] Removed Pages CNAME before R2 custom domain bind: {r['content']}")

    try:
        cf.request(
            "POST",
            f"/accounts/{account_id}/r2/buckets/{bucket}/domains/custom",
            payload={"domain": domain, "enabled": True, "zoneId": zone_id},
        )
        print(f"[CF] Bound R2 custom domain: {domain} -> bucket {bucket}")
    except CfHttpError as exc:
        if exc.status in (400, 409) and "already" in str(exc).lower():
            print(f"[CF] R2 custom domain already bound: {domain}")
        else:
            raise

    ensure_cache_rules(cf, zone_id, domain)


def deploy_pages(
    *,
    token: str,
    account_id: str,
    project: str,
    tag: str,
    compressed_name: str,
    compressed_bytes: bytes,
    manifest: dict[str, object],
) -> None:
    npx_cmd = shutil.which("npx.cmd") or shutil.which("npx")
    if not npx_cmd:
        raise RuntimeError("npx not found in PATH; install Node.js to run wrangler pages deploy")

    with tempfile.TemporaryDirectory(prefix="levelup_pages_") as tmp:
        stage = Path(tmp)
        rel_dir = stage / "releases" / tag
        rel_dir.mkdir(parents=True, exist_ok=True)
        (rel_dir / compressed_name).write_bytes(compressed_bytes)
        (stage / "update.json").write_text(
            json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
        )
        (stage / "_headers").write_text(
            "/update.json\n"
            "  Cache-Control: public, max-age=300, s-maxage=3600\n"
            "  Content-Type: application/json; charset=utf-8\n"
            "/releases/*\n"
            "  Cache-Control: public, max-age=86400, s-maxage=2592000, immutable\n"
            "  Content-Type: application/octet-stream\n",
            encoding="utf-8",
        )

        env = os.environ.copy()
        env["CLOUDFLARE_API_TOKEN"] = token
        env["CLOUDFLARE_ACCOUNT_ID"] = account_id
        cmd = [
            npx_cmd,
            "--yes",
            "wrangler",
            "pages",
            "deploy",
            str(stage),
            "--project-name",
            project,
            "--branch",
            "main",
            "--commit-dirty=true",
        ]
        print(f"[CF] Deploying to Pages project {project} via wrangler...")
        proc = subprocess.run(cmd, env=env, cwd=str(stage), text=True)
        if proc.returncode != 0:
            raise RuntimeError(f"wrangler pages deploy failed with exit code {proc.returncode}")


def upload_r2(
    *,
    cf: CfApi,
    account_id: str,
    bucket: str,
    tag: str,
    compressed_name: str,
    compressed_bytes: bytes,
    manifest: dict[str, object],
) -> None:
    artifact_key = f"releases/{tag}/{compressed_name}"
    cf.request(
        "PUT",
        f"/accounts/{account_id}/r2/buckets/{bucket}/objects/{artifact_key}",
        raw=compressed_bytes,
        extra_headers={
            "Content-Type": "application/octet-stream",
            "Cache-Control": "public, max-age=86400, s-maxage=2592000, immutable",
        },
    )
    print(f"[CF] Uploaded R2 object: {artifact_key} ({len(compressed_bytes):,} bytes)")

    manifest_bytes = (json.dumps(manifest, ensure_ascii=False, indent=2) + "\n").encode("utf-8")
    cf.request(
        "PUT",
        f"/accounts/{account_id}/r2/buckets/{bucket}/objects/update.json",
        raw=manifest_bytes,
        extra_headers={
            "Content-Type": "application/json; charset=utf-8",
            "Cache-Control": "public, max-age=300, s-maxage=3600",
        },
    )
    print(f"[CF] Uploaded R2 object: update.json ({len(manifest_bytes):,} bytes)")


def purge_manifest_cache(cf: CfApi, zone_id: str, domain: str) -> None:
    try:
        cf.request(
            "POST",
            f"/zones/{zone_id}/purge_cache",
            payload={"files": [f"https://{domain}/update.json"]},
        )
        print(f"[CF] Purged edge cache for https://{domain}/update.json")
    except Exception as exc:
        print(f"[CF] Warning: cache purge failed: {exc}", file=sys.stderr)


def parse_extra_mirrors(items: list[str], raw_len: int) -> list[dict[str, object]]:
    out = []
    for spec in items:
        if "=" not in spec:
            raise ValueError(f"Invalid --extra-mirror {spec!r}; expected NAME=URL[:ENCODING]")
        name, rest = spec.split("=", 1)
        encoding = "raw"
        url = rest
        for candidate in ("raw", "zstd", "gzip"):
            suffix = f":{candidate}"
            if rest.endswith(suffix):
                encoding = candidate
                url = rest[: -len(suffix)]
                break
        out.append({"name": name, "url": url, "encoding": encoding, "download_size": raw_len})
    return out


def resolve_nro_path(explicit: Path | None, tag: str, repo_root: Path) -> Path:
    if explicit is not None:
        return explicit
    dist_cand = repo_root / "dist" / asset_name(tag)
    if dist_cand.is_file():
        return dist_cand
    build_cand = repo_root / "build" / "switch" / "LevelUp-NX.nro"
    if build_cand.is_file():
        return build_cand
    raise FileNotFoundError(f"Missing NRO artifact: tried {dist_cand} and {build_cand}")


def main() -> int:
    repo_root = Path(__file__).resolve().parents[2]
    cfg = resolve_cf_config(repo_root)

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tag", required=True, help="Release tag vX.Y.Z")
    parser.add_argument("--nro", type=Path, help="Path to built LevelUp-NX NRO")
    parser.add_argument(
        "--target",
        choices=("pages", "r2"),
        default=cfg.get("CLOUDFLARE_TARGET", "pages"),
        help="Primary CDN target (default: pages; switch to r2 once enabled in CF dashboard)",
    )
    parser.add_argument("--repo", default=DEFAULT_REPO)
    parser.add_argument("--domain", default=cfg.get("CLOUDFLARE_CUSTOM_DOMAIN", DEFAULT_DOMAIN))
    parser.add_argument("--project", default=cfg.get("CLOUDFLARE_PAGES_PROJECT", DEFAULT_PROJECT))
    parser.add_argument("--bucket", default=cfg.get("CLOUDFLARE_R2_BUCKET", DEFAULT_BUCKET))
    parser.add_argument("--changelog", help="Inline changelog text")
    parser.add_argument("--notes-file", type=Path, help="Path to markdown release notes")
    parser.add_argument(
        "--extra-mirror",
        action="append",
        default=[],
        help="Extra fallback mirror as NAME=URL[:raw|zstd|gzip]",
    )
    parser.add_argument(
        "--write-repo-manifest",
        action="store_true",
        help="Also write update.json at repository root for GitHub/jsDelivr fallback",
    )
    parser.add_argument("--setup", action="store_true", help="Provision CF project/bucket, DNS, and Cache Rules")
    parser.add_argument("--apply", action="store_true", help="Deploy artifact & update.json to Cloudflare")
    args = parser.parse_args()

    nro_path = resolve_nro_path(args.nro, args.tag, repo_root)
    raw_bytes = nro_path.read_bytes()
    if len(raw_bytes) < 0x80 or raw_bytes[0x10:0x14] != b"NRO0":
        raise RuntimeError(f"Invalid NRO0 magic in {nro_path}")

    compressed_bytes = compress_zstd(raw_bytes, level=19)
    compressed_ext = ".zst"
    compressed_name = f"{asset_name(args.tag)}{compressed_ext}"

    if args.notes_file:
        changelog = args.notes_file.read_text(encoding="utf-8").strip()
    elif args.changelog:
        changelog = args.changelog.strip()
    else:
        changelog = extract_readme_changelog(repo_root / "README.md", args.tag)

    extra = parse_extra_mirrors(args.extra_mirror, len(raw_bytes))
    manifest = build_manifest(
        tag=args.tag,
        raw_bytes=raw_bytes,
        compressed_bytes=compressed_bytes,
        compressed_ext=compressed_ext,
        domain=args.domain,
        repo=args.repo,
        changelog=changelog,
        extra_mirrors=extra,
    )

    ratio = len(compressed_bytes) / len(raw_bytes) * 100.0
    print(
        f"[Pack] {nro_path.name}: raw={len(raw_bytes):,} B -> {compressed_name}={len(compressed_bytes):,} B ({ratio:.1f}%)"
    )
    print(f"[Pack] sha256={manifest['sha256']}")

    if args.write_repo_manifest:
        repo_manifest = repo_root / "update.json"
        repo_manifest.write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        print(f"[Pack] Wrote {repo_manifest}")

    if not args.setup and not args.apply:
        print("[Dry-run] manifest preview:")
        print(json.dumps(manifest, ensure_ascii=False, indent=2))
        return 0

    token = cfg.get("CLOUDFLARE_API_TOKEN", "")
    account_id = cfg.get("CLOUDFLARE_ACCOUNT_ID", "")
    zone_id = cfg.get("CLOUDFLARE_ZONE_ID", "")
    if not token or not account_id or not zone_id:
        raise RuntimeError("Missing CLOUDFLARE_API_TOKEN / CLOUDFLARE_ACCOUNT_ID / CLOUDFLARE_ZONE_ID")

    cf = CfApi(token)

    if args.setup:
        if args.target == "pages":
            setup_pages(cf, account_id, zone_id, args.project, args.domain)
        else:
            setup_r2(cf, account_id, zone_id, args.bucket, args.domain, args.project)

    if args.apply:
        if args.target == "pages":
            deploy_pages(
                token=token,
                account_id=account_id,
                project=args.project,
                tag=args.tag,
                compressed_name=compressed_name,
                compressed_bytes=compressed_bytes,
                manifest=manifest,
            )
        else:
            upload_r2(
                cf=cf,
                account_id=account_id,
                bucket=args.bucket,
                tag=args.tag,
                compressed_name=compressed_name,
                compressed_bytes=compressed_bytes,
                manifest=manifest,
            )
        purge_manifest_cache(cf, zone_id, args.domain)

    print(f"[Done] Primary manifest URL: https://{args.domain}/update.json")
    return 0


if __name__ == "__main__":
    sys.exit(main())
