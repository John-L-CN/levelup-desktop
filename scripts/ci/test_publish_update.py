"""Tests for update manifest generation and zstd compression."""

import hashlib
import tempfile
import unittest
from pathlib import Path

from publish_update import build_manifest, compress_zstd, extract_readme_changelog


class PublishUpdateTests(unittest.TestCase):
    def test_build_manifest_puts_cf_compressed_primary_first(self):
        raw = b"NRO0" + b"LevelUpPayload" * 1024
        compressed = compress_zstd(raw, level=9)
        self.assertLess(len(compressed), len(raw))

        manifest = build_manifest(
            tag="v0.3.4",
            raw_bytes=raw,
            compressed_bytes=compressed,
            compressed_ext=".zst",
            domain="levelup.niujuyan.de5.net",
            repo="John-L-CN/levelup-switch",
            changelog="test notes",
        )
        self.assertEqual(manifest["version"], "0.3.4")
        self.assertEqual(manifest["tag"], "v0.3.4")
        self.assertEqual(manifest["filename"], "LevelUp-NX-v0.3.4.nro")
        self.assertEqual(manifest["size"], len(raw))
        self.assertEqual(manifest["sha256"], hashlib.sha256(raw).hexdigest())

        mirrors = manifest["mirrors"]
        self.assertGreaterEqual(len(mirrors), 4)
        self.assertEqual(
            mirrors[0]["url"],
            "https://levelup.niujuyan.de5.net/releases/v0.3.4/LevelUp-NX-v0.3.4.nro.zst",
        )
        self.assertEqual(
            mirrors[1]["url"],
            "https://gh-proxy.com/https://github.com/John-L-CN/levelup-switch/releases/download/v0.3.4/LevelUp-NX-v0.3.4.nro.zst",
        )
        self.assertEqual(
            mirrors[2]["url"],
            "https://ghproxy.net/https://github.com/John-L-CN/levelup-switch/releases/download/v0.3.4/LevelUp-NX-v0.3.4.nro.zst",
        )
        self.assertEqual(
            mirrors[3]["url"],
            "https://github.com/John-L-CN/levelup-switch/releases/download/v0.3.4/LevelUp-NX-v0.3.4.nro.zst",
        )
        for mirror in mirrors[:4]:
            self.assertEqual(mirror["encoding"], "zstd")
            self.assertEqual(mirror["download_size"], len(compressed))

    def test_extract_readme_changelog(self):
        with tempfile.TemporaryDirectory() as tmp:
            readme = Path(tmp) / "README.md"
            readme.write_text(
                "#### v0.3.4（2026-11-28）\n\n- **UI 重构**：更快\n- 省电优化\n\n"
                "#### 待发布（unreleased）\n\n- 未发布内容\n\n"
                "#### v0.3.3\n- old\n",
                encoding="utf-8",
            )
            notes = extract_readme_changelog(readme, "v0.3.4")
            self.assertIn("UI 重构：更快", notes)
            self.assertNotIn("未发布内容", notes)
            self.assertNotIn("old", notes)


if __name__ == "__main__":
    unittest.main()
