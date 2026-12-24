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
        self.assertEqual(len(apps), 5)
        for entry in apps:
            build_catalog.validate_manifest_app(entry)
            self.assertRegex(entry["ref"], r"^[0-9a-f]{40}$")

    def test_validate_manifest_app_rejects_non_sha_refs(self):
        base = {
            "id": "demo_app",
            "name": "Demo App",
            "category": "Tools",
            "sd_category": "Tools",
            "version": "1.0",
            "description": "Demo description.",
            "repo": "https://github.com/example/demo.git",
            "ref": "a" * 40,
            "app_dir": ".",
            "fap_name": "demo_app.fap",
        }
        build_catalog.validate_manifest_app(base)

        for bad_ref in (
            None,
            "",
            "main",
            "dev",
            "master",
            "v1.0.0",
            "a" * 39,
            "a" * 41,
            "A" * 40,
            "g" * 40,
        ):
            entry = dict(base)
            if bad_ref is None:
                entry.pop("ref")
            else:
                entry["ref"] = bad_ref
            with self.assertRaises(
                ValueError, msg=f"expected rejection for ref={bad_ref!r}"
            ):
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

    def test_build_fap_with_ufbt_fetches_exact_sha(self):
        sha = "0123456789abcdef0123456789abcdef01234567"
        entry = {
            "id": "sample_app",
            "name": "Sample App",
            "category": "Tools",
            "sd_category": "Tools",
            "version": "1.0",
            "description": "Sample.",
            "repo": "https://github.com/example/sample.git",
            "ref": sha,
            "app_dir": "sub",
            "fap_name": "sample_app.fap",
        }
        calls: list[tuple[list[str], Path | None]] = []

        def fake_run(cmd, **kwargs):
            cwd = kwargs.get("cwd")
            calls.append((cmd, cwd))
            if cmd == ["git", "checkout", "FETCH_HEAD"]:
                (Path(cwd) / "sub").mkdir(parents=True, exist_ok=True)
            elif cmd == ["ufbt"]:
                dist = Path(cwd) / "dist"
                dist.mkdir(parents=True, exist_ok=True)
                (dist / "sample_app.fap").write_bytes(b"\x7fELF-sample")
            return None

        real_run = build_catalog.subprocess.run
        build_catalog.subprocess.run = fake_run
        try:
            with tempfile.TemporaryDirectory() as tmp:
                built = build_catalog.build_fap_with_ufbt(entry, Path(tmp))
                self.assertEqual(built.name, "sample_app.fap")
                repo_dir = Path(tmp) / "sample_app"
                self.assertEqual(
                    calls,
                    [
                        (["git", "init"], repo_dir),
                        (["git", "remote", "add", "origin", entry["repo"]], repo_dir),
                        (["git", "fetch", "--depth", "1", "origin", sha], repo_dir),
                        (["git", "checkout", "FETCH_HEAD"], repo_dir),
                        (["ufbt"], repo_dir / "sub"),
                    ],
                )
        finally:
            build_catalog.subprocess.run = real_run

    def test_build_fap_with_ufbt_rejects_branch_ref(self):
        entry = {
            "id": "branch_app",
            "name": "Branch App",
            "category": "Tools",
            "sd_category": "Tools",
            "version": "1.0",
            "description": "Mutable branch.",
            "repo": "https://github.com/example/branch.git",
            "ref": "main",
            "app_dir": ".",
            "fap_name": "branch_app.fap",
        }
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaises(ValueError):
                build_catalog.build_fap_with_ufbt(entry, Path(tmp))

    def test_missing_app_dir_is_a_partial_build_warning(self):
        # A manifest entry whose app folder no longer exists upstream must not
        # crash the whole catalog step when --allow-partial is set (as long as
        # at least one other app succeeds).
        entry = {
            "id": "gone_app",
            "name": "Gone App",
            "category": "Tools",
            "sd_category": "Tools",
            "version": "1.0",
            "description": "Folder was removed upstream.",
            "repo": "https://github.com/example/repo.git",
            "ref": "deadbeef" * 5,
            "app_dir": "gone_app",
            "fap_name": "gone_app.fap",
        }

        def fake_run(cmd, **kwargs):
            if cmd[0] == "git":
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

    def test_generate_catalog_fails_when_zero_apps_succeed_even_with_allow_partial(
        self,
    ):
        manifest = json.loads(
            (ROOT / ".github" / "workflow_data" / "catalog_apps.json").read_text(
                encoding="utf-8"
            )
        )["apps"]

        # 1. Prebuilt mode with empty directory and allow_partial=True
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            empty_prebuilt = tmp_path / "prebuilt"
            out_dir = tmp_path / "out"
            empty_prebuilt.mkdir()
            with self.assertRaises(RuntimeError):
                build_catalog.generate_catalog(
                    tag="flpw-dev",
                    api_version="88.3",
                    manifest_apps=manifest,
                    out_dir=out_dir,
                    prebuilt_dir=empty_prebuilt,
                    allow_partial=True,
                )
            self.assertFalse((out_dir / "catalog.json").exists())

        # 2. SDK build mode when every app build fails under allow_partial=True
        def fake_run(cmd, **kwargs):
            if cmd[:2] == ["ufbt", "update"]:
                return None
            raise build_catalog.subprocess.CalledProcessError(1, cmd)

        real_run = build_catalog.subprocess.run
        build_catalog.subprocess.run = fake_run
        try:
            with tempfile.TemporaryDirectory() as tmp:
                tmp_path = Path(tmp)
                sdk_zip = tmp_path / "flipper-z-f7-sdk-flpw-dev.zip"
                sdk_zip.write_bytes(b"PK\x05\x06" + b"\x00" * 18)
                out_dir = tmp_path / "out"
                with self.assertRaises(RuntimeError):
                    build_catalog.generate_catalog(
                        tag="flpw-dev",
                        api_version="88.3",
                        manifest_apps=manifest,
                        out_dir=out_dir,
                        sdk_path=sdk_zip,
                        allow_partial=True,
                    )
                self.assertFalse((out_dir / "catalog.json").exists())
        finally:
            build_catalog.subprocess.run = real_run

    def test_catalog_requirements_pin_versions_and_hashes(self):
        req_path = ROOT / ".github" / "workflow_data" / "catalog-requirements.txt"
        text = req_path.read_text(encoding="utf-8")
        self.assertIn("ufbt==", text)
        self.assertIn("--hash=sha256:", text)
        # Join line continuations and check every non-comment entry has == and --hash=sha256:
        logical_lines: list[str] = []
        buf = ""
        for raw in text.splitlines():
            stripped = raw.strip()
            if not stripped or stripped.startswith("#"):
                continue
            if stripped.endswith("\\"):
                buf += stripped[:-1].strip() + " "
            else:
                logical_lines.append((buf + stripped).strip())
                buf = ""
        self.assertGreaterEqual(len(logical_lines), 1)
        for line in logical_lines:
            self.assertRegex(
                line,
                r"^[A-Za-z0-9_.-]+==[A-Za-z0-9.+-]+\s+.*--hash=sha256:[0-9a-f]{64}",
            )

    def test_workflows_isolate_catalog_build(self):
        build_yml = (ROOT / ".github" / "workflows" / "build.yml").read_text(
            encoding="utf-8"
        )
        release_yml = (ROOT / ".github" / "workflows" / "release.yml").read_text(
            encoding="utf-8"
        )

        # catalog-build job exists in build.yml with read-only permissions and distinct artifact
        cb_idx = build_yml.index("\n  catalog-build:\n")
        ha_idx = build_yml.index("\n  hostauth-release:\n")
        cb_job = build_yml[cb_idx:ha_idx]
        self.assertIn("needs: build", cb_job)
        self.assertIn("contents: read", cb_job)
        self.assertIn("actions: read", cb_job)
        self.assertNotIn("contents: write", cb_job)
        self.assertIn('pip" install --quiet --require-hashes', cb_job)
        self.assertIn(".github/workflow_data/catalog-requirements.txt", cb_job)
        self.assertIn(
            "name: flipware-catalog-${{ needs.build.outputs.suffix }}", cb_job
        )
        self.assertIn(
            "actions/upload-artifact@ea165f8d65b6e75b540449e92b4886f43607fa02", cb_job
        )

        # release caller job depends on catalog-build
        rel_idx = build_yml.index("\n  release:\n")
        emu_idx = build_yml.index("\n  emulator:\n")
        self.assertIn(
            "needs: [build, hostauth-release, catalog-build]",
            build_yml[rel_idx:emu_idx],
        )

        # dev-release and release.yml delegate packaging to action.yml with no pip install, ufbt, or job-level GH_TOKEN
        action_yml = (
            ROOT / ".github" / "actions" / "package-release" / "action.yml"
        ).read_text(encoding="utf-8")
        dev_idx = build_yml.index("\n  dev-release:\n")
        dev_job = build_yml[dev_idx:]
        self.assertIn("needs: [build, emulator, catalog-build]", dev_job)
        self.assertIn("uses: ./.github/actions/package-release", dev_job)
        self.assertNotIn("pip install", dev_job)
        self.assertNotIn("ufbt", dev_job)
        self.assertNotIn("build_catalog.py", dev_job)
        self.assertNotIn("    env:\n      GH_TOKEN:", dev_job)

        # release.yml has no pip install, no ufbt, no build_catalog.py, and no job-level GH_TOKEN
        self.assertIn("uses: ./.github/actions/package-release", release_yml)
        self.assertNotIn("pip install", release_yml)
        self.assertNotIn("ufbt", release_yml)
        self.assertNotIn("build_catalog.py", release_yml)
        self.assertNotIn("    env:\n      GH_TOKEN:", release_yml)

        # Shared composite action verifies the isolated catalog artifact without running pip/ufbt
        self.assertNotIn("pip install", action_yml)
        self.assertNotIn("ufbt", action_yml)
        self.assertNotIn("build_catalog.py", action_yml)
        self.assertIn("flipware-catalog-$ARTIFACT_SUFFIX", action_yml)
        self.assertIn("release.py verify-catalog", action_yml)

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
