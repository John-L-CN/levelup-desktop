"""Tests for GitHub release asset synchronization (.nro + .nro.zst)."""

import tempfile
import unittest
from pathlib import Path

from publish_release import compressed_asset_name, resolve_nro, sync_release_assets


class _FakeApi:
    def __init__(self, initial_assets: list[dict[str, object]]):
        self.assets = list(initial_assets)
        self.calls: list[tuple[str, str]] = []
        self._next_id = 100

    def request(self, method: str, path: str, payload=None, raw=None, ctype=None):
        del payload, ctype
        self.calls.append((method, path))
        if method == "GET" and path.endswith("/releases/1"):
            return 200, {"id": 1, "tag_name": "v0.4.15", "assets": list(self.assets)}
        if method == "DELETE" and "/releases/assets/" in path:
            asset_id = int(path.rsplit("/", 1)[-1])
            self.assets = [a for a in self.assets if a["id"] != asset_id]
            return 204, None
        if method == "POST" and path.startswith("https://uploads.github.com/upload?name="):
            name = path.split("name=", 1)[1]
            self._next_id += 1
            entry = {"id": self._next_id, "name": name, "size": len(raw or b"")}
            self.assets.append(entry)
            return 201, entry
        raise AssertionError(f"unexpected request: {method} {path}")


class PublishReleaseTests(unittest.TestCase):
    def test_compressed_asset_name(self):
        self.assertEqual(compressed_asset_name("v0.4.15"), "LevelUp-NX-v0.4.15.nro.zst")

    def test_resolve_nro_prefers_dist_tagged_build(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "dist").mkdir()
            (root / "build" / "switch").mkdir(parents=True)
            dist_nro = root / "dist" / "LevelUp-NX-v0.4.15.nro"
            build_nro = root / "build" / "switch" / "LevelUp-NX.nro"
            dist_nro.write_bytes(b"dist")
            build_nro.write_bytes(b"build")
            self.assertEqual(resolve_nro(None, tag="v0.4.15", root=root), dist_nro)
            dist_nro.unlink()
            self.assertEqual(resolve_nro(None, tag="v0.4.15", root=root), build_nro)

    def test_sync_release_assets_replaces_with_nro_and_zst(self):
        api = _FakeApi(initial_assets=[{"id": 1, "name": "old.zip"}])
        release = {
            "id": 1,
            "tag_name": "v0.4.15",
            "upload_url": "https://uploads.github.com/upload{?name,label}",
        }
        names = sync_release_assets(
            api,
            "John-L-CN/levelup-switch",
            release,
            [
                ("LevelUp-NX-v0.4.15.nro", b"raw-nro"),
                ("LevelUp-NX-v0.4.15.nro.zst", b"zst-nro"),
            ],
        )
        self.assertEqual(names, ["LevelUp-NX-v0.4.15.nro", "LevelUp-NX-v0.4.15.nro.zst"])


if __name__ == "__main__":
    unittest.main()
