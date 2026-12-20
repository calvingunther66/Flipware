#!/usr/bin/env python3
"""Tests for .github/workflow_data/build_catalog.py and catalog_apps.json."""

import hashlib
import importlib.util
import json
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
SPEC = importlib.util.spec_from_file_location(
    "build_catalog", ROOT / ".github" / "workflow_data" / "build_catalog.py"
)
build_catalog = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(build_catalog)


class TestBuildCatalog(unittest.TestCase):
    def test_curated_manifest_is_valid(self):
        manifest_path = ROOT / ".github" / "workflow_data" / "catalog_apps.json"
        data = json.loads(manifest_path.read_text(encoding="utf-8"))
        self.assertEqual(data.get("schema_version"), 1)
        apps = data.get("apps", [])
        self.assertGreaterEqual(len(apps), 4)
        for entry in apps:
            build_catalog.validate_manifest_app(entry)

    def test_generate_catalog_from_prebuilt_dir(self):
        manifest = json.loads(
            (ROOT / ".github" / "workflow_data" / "catalog_apps.json").read_text(
                encoding="utf-8"
            )
        )["apps"]
        api_version = build_catalog.read_api_version(
            ROOT / "targets" / "f7" / "api_symbols.csv"
        )

        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            prebuilt = tmp_path / "prebuilt"
            out_dir = tmp_path / "out"
            prebuilt.mkdir()
            for entry in manifest:
                (prebuilt / entry["fap_name"]).write_bytes(
                    b"\x7fELF-test-" + entry["id"].encode("utf-8")
                )

            catalog = build_catalog.generate_catalog(
                tag="flpw-003",
                api_version=api_version,
                manifest_apps=manifest,
                out_dir=out_dir,
                prebuilt_dir=prebuilt,
            )

            self.assertEqual(catalog["tag"], "flpw-003")
            self.assertEqual(catalog["api_version"], api_version)
            self.assertEqual(catalog["sdk_asset"], "flipper-z-f7-sdk-flpw-003.zip")
            self.assertEqual(len(catalog["apps"]), len(manifest))

            written = json.loads((out_dir / "catalog.json").read_text(encoding="utf-8"))
            self.assertEqual(written["tag"], "flpw-003")
            for item in written["apps"]:
                fap_bytes = (out_dir / item["file"]).read_bytes()
                self.assertEqual(item["size"], len(fap_bytes))
                self.assertEqual(item["sha256"], hashlib.sha256(fap_bytes).hexdigest())
                self.assertEqual(item["md5"], hashlib.md5(fap_bytes).hexdigest())
                self.assertEqual(item["api_version"], api_version)
                self.assertEqual(item["alias"], item["id"])
                self.assertEqual(item["source"], "flipware")

    def test_ufbt_update_passes_hw_target_with_sdk_url(self):
        # uFBT exits with "HW target must be specified when using direct SDK
        # URL" unless --hw-target is given alongside --url.
        with tempfile.TemporaryDirectory() as tmp:
            sdk = Path(tmp) / "flipper-z-f7-sdk-flpw-dev-test.zip"
            cmd = build_catalog.ufbt_update_command(sdk)
        self.assertEqual(cmd[:2], ["ufbt", "update"])
        self.assertIn("--hw-target=f7", cmd)
        self.assertIn(f"--url={sdk.resolve().as_uri()}", cmd)

    def test_missing_app_dir_is_a_partial_build_warning(self):
        # A manifest entry whose app folder no longer exists upstream must not
        # crash the whole catalog step when --allow-partial is set.
        entry = {
            "id": "gone_app",
            "name": "Gone App",
            "category": "Tools",
            "sd_category": "Tools",
            "version": "1.0",
            "description": "Folder was removed upstream.",
            "repo": "https://example.invalid/repo.git",
            "ref": "main",
            "app_dir": "gone_app",
            "fap_name": "gone_app.fap",
        }

        def fake_run(cmd, **kwargs):
            if cmd[:2] == ["git", "clone"]:
                Path(cmd[-1]).mkdir(parents=True)
                return None
            raise AssertionError(f"unexpected command {cmd}")

        real_run = build_catalog.subprocess.run
        build_catalog.subprocess.run = fake_run
        try:
            with tempfile.TemporaryDirectory() as tmp:
                with self.assertRaises(RuntimeError):
                    build_catalog.build_fap_with_ufbt(entry, Path(tmp))
        finally:
            build_catalog.subprocess.run = real_run

    def test_all_eleven_categories_are_allowed(self):
        expected = {
            "Sub-GHz",
            "RFID",
            "NFC",
            "Infrared",
            "GPIO",
            "iButton",
            "USB",
            "Games",
            "Media",
            "Tools",
            "Bluetooth",
        }
        self.assertEqual(build_catalog.ALLOWED_CATEGORIES, expected)


if __name__ == "__main__":
    unittest.main()
