"""Tests for the Gizlet update manifest generator."""

import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import publish_gizlet_update as gizlet_update


class PublishGizletUpdateTests(unittest.TestCase):
    def test_extract_changelog_stops_at_next_heading(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "README.md").write_text(
                "### 变更记录\n\n"
                "#### v0.5.4（2026-12-15，**修复版**）\n\n"
                "- Store 页面修复\n"
                "- 隐私说明更新\n\n"
                "#### 待发布（unreleased）\n\n"
                "- 未发布内容\n\n"
                "#### v0.5.3\n"
                "- old release\n",
                encoding="utf-8",
            )
            with patch.object(gizlet_update, "ROOT", root):
                notes = gizlet_update.extract_changelog("v0.5.4")
            self.assertEqual(notes, "- Store 页面修复\n- 隐私说明更新")

    def test_build_manifest_uses_the_package_name_and_digest(self):
        with tempfile.TemporaryDirectory() as tmp:
            package = Path(tmp) / "io.github.levelup.levelup-0.5.4-aarch64-unknown-linux-gnu-lite.gzl"
            package.write_bytes(b"gzl-payload")
            manifest = gizlet_update.build_manifest(
                tag="v0.5.4",
                gzl=package,
                repo="John-L-CN/levelup-linux-handheld",
                changelog="- test",
            )
        self.assertEqual(manifest["version"], "0.5.4")
        self.assertEqual(manifest["tag"], "v0.5.4")
        self.assertEqual(manifest["filename"], package.name)
        self.assertEqual(manifest["size"], len(b"gzl-payload"))
        self.assertEqual(manifest["sha256"], gizlet_update.hashlib.sha256(b"gzl-payload").hexdigest())
        self.assertEqual(len(manifest["mirrors"]), 4)
        self.assertTrue(all(m["download_size"] == len(b"gzl-payload") for m in manifest["mirrors"]))
        json.dumps(manifest)


if __name__ == "__main__":
    unittest.main()
