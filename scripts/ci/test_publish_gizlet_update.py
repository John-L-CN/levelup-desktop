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
                "### 鍙樻洿璁板綍\n\n"
                "#### v0.5.4锛?026-12-15锛?*淇鐗?*锛塡n\n"
                "- Store 椤甸潰淇\n"
                "- 闅愮璇存槑鏇存柊\n\n"
                "#### 寰呭彂甯冿紙unreleased锛塡n\n"
                "- 鏈彂甯冨唴瀹筡n\n"
                "#### v0.5.3\n"
                "- old release\n",
                encoding="utf-8",
            )
            with patch.object(gizlet_update, "ROOT", root):
                notes = gizlet_update.extract_changelog("v0.5.4")
            self.assertEqual(notes, "- Store 椤甸潰淇\n- 闅愮璇存槑鏇存柊")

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
