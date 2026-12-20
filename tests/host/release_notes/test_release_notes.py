"""Host test for .github/workflow_data/release.py: release notes show only the
CHANGELOG.md section of the tag being released, -rc tags are pre-releases, and
SHA256SUMS lists the release files.
  python3 -I tests/host/release_notes/test_release_notes.py   (or run.sh)
"""

import importlib.util
import hashlib
import json
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))

spec = importlib.util.spec_from_file_location(
    "release", os.path.join(ROOT, ".github", "workflow_data", "release.py")
)
release = importlib.util.module_from_spec(spec)
spec.loader.exec_module(release)

SAMPLE = """# Changelog

Intro text that is never part of a release.

## Unreleased

### Added
- Not released yet

## flpw-002 - 2027-03-01

### Fixed
- Two

## flpw-001 - 2027-01-15

### Added
- One
- One more

## flpw-0010 - 2028-01-01

### Added
- Ten
"""


class ExtractSection(unittest.TestCase):
    def test_only_the_tags_section(self):
        out = release.extract_section(SAMPLE, "flpw-001")
        self.assertEqual(out, "### Added\n- One\n- One more")

    def test_first_and_last_sections(self):
        self.assertEqual(
            release.extract_section(SAMPLE, "flpw-002"), "### Fixed\n- Two"
        )
        self.assertEqual(
            release.extract_section(SAMPLE, "flpw-0010"), "### Added\n- Ten"
        )

    def test_tag_is_not_a_prefix_match(self):
        self.assertIsNone(release.extract_section(SAMPLE, "flpw-00"))
        self.assertIsNone(release.extract_section(SAMPLE, "flpw-003"))

    def test_unreleased_is_not_picked_for_a_tag(self):
        self.assertNotIn(
            "Not released yet", release.extract_section(SAMPLE, "flpw-002")
        )

    def test_bracketed_heading_and_bare_heading(self):
        self.assertEqual(
            release.extract_section("## [flpw-001] - x\n- a\n", "flpw-001"), "- a"
        )
        self.assertEqual(
            release.extract_section("## flpw-001\n- a\n## flpw-000\n- b", "flpw-001"),
            "- a",
        )

    def test_empty_section_is_missing(self):
        self.assertIsNone(
            release.extract_section("## flpw-001\n\n## flpw-000\n- b\n", "flpw-001")
        )

    def test_real_changelog(self):
        with open(os.path.join(ROOT, "CHANGELOG.md")) as f:
            text = f.read()
        # Unreleased is empty right after a release, so check a released section.
        self.assertRegex(text, r"(?m)^## Unreleased$")
        out = release.extract_section(text, "flpw-001")
        self.assertIsNotNone(out)
        self.assertIn("### Added", out)
        self.assertNotIn("Momentum's unreleased changelog", out)


class Tags(unittest.TestCase):
    def test_release_tags(self):
        self.assertEqual(release.parse_tag("flpw-001"), ("flpw-001", False))
        self.assertEqual(release.parse_tag("flpw-001-rc1"), ("flpw-001", True))
        self.assertEqual(release.parse_tag("flpw-12-rc10"), ("flpw-12", True))
        self.assertEqual(release.parse_tag("flpw-dev"), ("flpw-dev", True))

    def test_not_release_tags(self):
        for tag in (
            "",
            "flpw-",
            "flpw-001-beta",
            "flpw-001-rc",
            "v1",
            "flpw-001rc1",
            "flpw-001-rc1x",
            "xflpw-001",
            "flpw-001\n",
        ):
            self.assertIsNone(release.parse_tag(tag), tag)

    def test_rc_is_prerelease(self):
        self.assertTrue(release.is_prerelease("flpw-001-rc2"))
        self.assertTrue(release.is_prerelease("flpw-dev"))
        self.assertFalse(release.is_prerelease("flpw-001"))
        self.assertFalse(release.is_prerelease("whatever"))


class NotesBody(unittest.TestCase):
    def test_final_tag_needs_its_own_section(self):
        self.assertIsNone(release.release_notes_body(SAMPLE, "flpw-003"))
        # Unreleased is never used for a final release.
        self.assertIsNone(
            release.release_notes_body("## Unreleased\n- x\n", "flpw-001")
        )

    def test_rc_prefers_its_own_then_final_then_unreleased(self):
        own = "## Unreleased\n- u\n## flpw-001 - d\n- f\n## flpw-001-rc1 - d\n- r\n"
        self.assertEqual(release.release_notes_body(own, "flpw-001-rc1"), "- r")
        self.assertEqual(release.release_notes_body(own, "flpw-001-rc2"), "- f")
        self.assertEqual(
            release.release_notes_body("## Unreleased\n- u\n", "flpw-001-rc1"), "- u"
        )
        self.assertIsNone(release.release_notes_body("# nothing\n", "flpw-001-rc1"))

    def test_dev_uses_unreleased_and_commit_sha(self):
        self.assertEqual(
            release.release_notes_body(SAMPLE, "flpw-dev"),
            "### Added\n- Not released yet",
        )
        self.assertEqual(
            release.release_notes_body("## Unreleased\n\n## flpw-001 - d\n- a\n", "flpw-dev"),
            "No unreleased changelog entries yet.",
        )
        with open(os.path.join(ROOT, ".github", "workflow_data", "release.md")) as f:
            template = f.read()
        sha = "a1b2c3d4e5f60718293a4b5c6d7e8f9012345678"
        notes = release.render_notes(template, "flpw-dev", "### Added\n- Dev change", commit=sha)
        self.assertTrue(notes.startswith("> **Development build.**"))
        self.assertIn("a1b2c3d4", notes)
        self.assertIn(f"commit/{sha}", notes)
        self.assertIn(
            "releases/download/flpw-dev/flipper-z-f7-update-flpw-dev-a1b2c3d4.tgz",
            notes,
        )
        self.assertIn(
            "releases/download/flpw-dev/flipper-z-f7-update-flpw-dev-a1b2c3d4.zip",
            notes,
        )
        self.assertIn(
            "releases/download/flpw-dev/flipper-z-f7-full-flpw-dev-a1b2c3d4.dfu",
            notes,
        )
        self.assertIn(
            "releases/download/flpw-dev/flipper-z-f7-sdk-flpw-dev-a1b2c3d4.zip",
            notes,
        )
        for archive in (
            "flipware-auth-macos.tar.gz",
            "flipware-auth-windows.zip",
            "flipware-auth-linux.tar.gz",
        ):
            self.assertIn(f"releases/download/flpw-dev/{archive}", notes)
        self.assertIn("releases/download/flpw-dev/SHA256SUMS", notes)
        self.assertIn("blob/dev/CHANGELOG.md#unreleased", notes)
        self.assertIn("- Dev change", notes)
        for urlpart in notes.split("https://")[1:]:
            self.assertTrue(
                urlpart.startswith("github.com/calvingunther66/Flipware"),
                urlpart[:60],
            )

    def test_render_uses_flipware_links_only(self):
        with open(os.path.join(ROOT, ".github", "workflow_data", "release.md")) as f:
            template = f.read()
        final = release.render_notes(template, "flpw-001", "- changes {with braces}")
        self.assertIn(
            "https://lab.flipper.net/?url=https%3A%2F%2Fflipware-fw.dev%2Fapi%2Fdownload%2Fflpw-001%2Fflipper-z-f7-update-flpw-001.tgz&channel=release&version=flpw-001",
            final,
        )
        self.assertIn(
            "releases/download/flpw-001/flipper-z-f7-update-flpw-001.tgz", final
        )
        self.assertIn(
            "releases/download/flpw-001/flipper-z-f7-update-flpw-001.zip", final
        )
        self.assertIn(
            "releases/download/flpw-001/flipper-z-f7-full-flpw-001.dfu", final
        )
        self.assertIn("releases/download/flpw-001/flipper-z-f7-sdk-flpw-001.zip", final)
        self.assertIn("releases/download/flpw-001/SHA256SUMS", final)
        self.assertIn("- changes {with braces}", final)
        self.assertNotIn("Release candidate", final)
        self.assertNotIn("{", final.replace("{with braces}", ""))
        rc = release.render_notes(template, "flpw-001-rc1", "- x")
        self.assertTrue(rc.startswith("> **Release candidate.**"))
        self.assertIn(
            "https://lab.flipper.net/?url=https%3A%2F%2Fflipware-fw.dev%2Fapi%2Fdownload%2Fflpw-001-rc1%2Fflipper-z-f7-update-flpw-001-rc1.tgz&channel=release-candidate&version=flpw-001-rc1",
            rc,
        )
        for text in (final, rc):
            for urlpart in text.split("https://")[1:]:
                self.assertTrue(
                    urlpart.startswith("github.com/calvingunther66/Flipware")
                    or urlpart.startswith(
                        "lab.flipper.net/?url=https%3A%2F%2Fflipware-fw.dev%2Fapi%2Fdownload%2F"
                    ),
                    urlpart[:80],
                )
            for banned in (
                "Next-Flip",
                "Momentum",
                "discord",
                "patreon",
                "ko-fi",
                "sponsor",
            ):
                self.assertNotIn(banned.lower(), text.lower())


class Sums(unittest.TestCase):
    def test_sha256sums_format_and_order(self):
        with tempfile.TemporaryDirectory() as d:
            paths = []
            for name, data in (("b.zip", b"bbb"), ("a.dfu", b"a" * 3_000_000)):
                path = os.path.join(d, name)
                with open(path, "wb") as f:
                    f.write(data)
                paths.append(path)
            out = release.sha256sums(paths)
            expect = "".join(
                f"{hashlib.sha256(data).hexdigest()}  {name}\n"
                for name, data in (("a.dfu", b"a" * 3_000_000), ("b.zip", b"bbb"))
            )
            self.assertEqual(out, expect)

    def test_command_line(self):
        script = os.path.join(ROOT, ".github", "workflow_data", "release.py")
        with tempfile.TemporaryDirectory() as d:
            payload = os.path.join(d, "x.tgz")
            with open(payload, "wb") as f:
                f.write(b"hello")
            sums = os.path.join(d, "SHA256SUMS")
            subprocess.run(
                [sys.executable, "-I", script, "sums", "--out", sums, payload],
                check=True,
            )
            with open(sums) as f:
                self.assertEqual(
                    f.read(), hashlib.sha256(b"hello").hexdigest() + "  x.tgz\n"
                )
            self.assertEqual(
                subprocess.run(
                    [sys.executable, "-I", script, "is-prerelease", "flpw-001-rc1"],
                    capture_output=True,
                    text=True,
                ).stdout.strip(),
                "true",
            )
            self.assertNotEqual(
                subprocess.run(
                    [sys.executable, "-I", script, "check-tag", "v1"],
                    capture_output=True,
                ).returncode,
                0,
            )
            self.assertEqual(
                subprocess.run(
                    [sys.executable, "-I", script, "check-tag", "flpw-001"],
                    capture_output=True,
                ).returncode,
                0,
            )

    def test_notes_command_fails_without_section(self):
        script = os.path.join(ROOT, ".github", "workflow_data", "release.py")
        with tempfile.TemporaryDirectory() as d:
            log = os.path.join(d, "CHANGELOG.md")
            with open(log, "w") as f:
                f.write("## Unreleased\n- x\n")
            out = os.path.join(d, "notes.md")
            tpl = os.path.join(ROOT, ".github", "workflow_data", "release.md")
            cmd = [
                sys.executable,
                "-I",
                script,
                "notes",
                "--changelog",
                log,
                "--template",
                tpl,
                "--out",
                out,
                "--tag",
            ]
            result = subprocess.run(cmd + ["flpw-001"], capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("no section", result.stderr)
            self.assertFalse(os.path.exists(out))
            self.assertEqual(
                subprocess.run(cmd + ["flpw-001-rc1"], capture_output=True).returncode,
                0,
            )
            with open(out) as f:
                self.assertIn("- x", f.read())


class BuildWorkflow(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(os.path.join(ROOT, ".github", "workflows", "build.yml")) as f:
            cls.build_yml = f.read()

    def test_dev_release_includes_hostauth(self):
        dev_idx = self.build_yml.index("\n  dev-release:\n")
        dev_job = self.build_yml[dev_idx:]
        self.assertIn("needs: [build, hostauth, emulator, catalog-build]", dev_job)
        self.assertIn('--name "flipware-auth-$os_name"', dev_job)
        for archive in (
            "flipware-auth-macos.tar.gz",
            "flipware-auth-windows.zip",
            "flipware-auth-linux.tar.gz",
        ):
            self.assertIn(f'"{archive}"', dev_job)
        self.assertIn('sum_inputs+=("release-files/$file")', dev_job)
        self.assertIn("release.py sums --out release-files/SHA256SUMS", dev_job)
        self.assertIn('"${sum_inputs[@]}"', dev_job)
        self.assertIn("(cd release-files && sha256sum --check SHA256SUMS)", dev_job)

    def test_hostauth_macos_signing_notarization_and_cleanup(self):
        hostauth_idx = self.build_yml.index("\n  hostauth:\n")
        release_idx = self.build_yml.index("\n  release:\n")
        job = self.build_yml[hostauth_idx:release_idx]

        sign_idx = job.index('name: "Sign and notarize macOS flipware-auth"')
        cleanup_idx = job.index('name: "Clean up macOS signing keychain and certificate"')
        smoke_idx = job.index('name: "Smoke test and package macOS flipware-auth"')
        self.assertLess(sign_idx, cleanup_idx)
        self.assertLess(cleanup_idx, smoke_idx)

        sign_step = job[sign_idx:cleanup_idx]
        self.assertIn("github.event_name == 'push'", sign_step)
        self.assertIn("github.ref == 'refs/heads/dev'", sign_step)
        self.assertIn("startsWith(github.ref, 'refs/tags/flpw-')", sign_step)
        self.assertIn('if [[ "$GITHUB_REF" == refs/tags/flpw-* ]] ; then', sign_step)
        self.assertIn(
            "::error::Missing required macOS signing/notarization secret(s):",
            sign_step,
        )
        self.assertIn("::notice::Missing macOS signing secret(s)", sign_step)
        self.assertIn("codesign --force --options runtime --timestamp", sign_step)
        self.assertIn("xcrun notarytool submit", sign_step)
        self.assertIn("--wait", sign_step)
        self.assertIn("codesign --verify --strict --verbose=2", sign_step)

        cleanup_step = job[cleanup_idx:smoke_idx]
        self.assertIn("if: always() && matrix.os_name == 'macos'", cleanup_step)
        self.assertIn("security delete-keychain", cleanup_step)

        smoke_step = job[smoke_idx : job.index('name: "Build standalone Linux flipware-auth"')]
        self.assertIn("dist/hostauth/bin/flipware-auth --help", smoke_step)
        self.assertIn("dist/hostauth/bin/flipware-auth selftest", smoke_step)
        self.assertIn("flipware-auth-macos.tar.gz", smoke_step)

    def test_hostauth_windows_signing_and_cleanup(self):
        hostauth_idx = self.build_yml.index("\n  hostauth:\n")
        release_idx = self.build_yml.index("\n  release:\n")
        job = self.build_yml[hostauth_idx:release_idx]

        sign_idx = job.index('name: "Sign Windows flipware-auth"')
        cleanup_idx = job.index('name: "Clean up Windows signing certificate"')
        smoke_idx = job.index('name: "Smoke test and package Windows flipware-auth"')
        self.assertLess(sign_idx, cleanup_idx)
        self.assertLess(cleanup_idx, smoke_idx)

        sign_step = job[sign_idx:cleanup_idx]
        self.assertIn("github.event_name == 'push'", sign_step)
        self.assertIn("github.ref == 'refs/heads/dev'", sign_step)
        self.assertIn("startsWith(github.ref, 'refs/tags/flpw-')", sign_step)
        self.assertIn('if ($env:GITHUB_REF -like "refs/tags/flpw-*") {', sign_step)
        self.assertIn("::error::Missing required Windows signing secret(s):", sign_step)
        self.assertIn("::notice::Missing Windows signing secret(s)", sign_step)
        self.assertIn("$signtool sign /fd SHA256 /tr $timestampUrl /td SHA256", sign_step)
        self.assertIn("$signtool verify /pa /v dist\\hostauth\\bin\\flipware-auth.exe", sign_step)

        cleanup_step = job[cleanup_idx:smoke_idx]
        self.assertIn("if: always() && matrix.os_name == 'windows'", cleanup_step)
        self.assertIn("flipware-sign.pfx", cleanup_step)

        smoke_step = job[smoke_idx : job.index('name: "Upload hostauth archive"')]
        self.assertIn("dist\\hostauth\\bin\\flipware-auth.exe --help", smoke_step)
        self.assertIn("dist\\hostauth\\bin\\flipware-auth.exe selftest", smoke_step)
        self.assertIn("flipware-auth-windows.zip", smoke_step)


class VgmTagPin(unittest.TestCase):
    def test_reads_repo_vgm_tag_file(self):
        tag_file = os.path.join(ROOT, ".github", "workflow_data", "vgm_tag.txt")
        tag = release.read_vgm_tag(tag_file)
        self.assertRegex(tag, r"^[A-Za-z0-9._-]+$")

    def test_ignores_comments_and_blank_lines(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "vgm_tag.txt")
            with open(p, "w") as f:
                f.write("# comment\n\n  v1.2.3  # inline comment\n")
            self.assertEqual(release.read_vgm_tag(p), "v1.2.3")

    def test_rejects_missing_empty_or_multi_tag_files(self):
        with tempfile.TemporaryDirectory() as d:
            missing = os.path.join(d, "missing.txt")
            with self.assertRaises(ValueError):
                release.read_vgm_tag(missing)

            empty = os.path.join(d, "empty.txt")
            with open(empty, "w") as f:
                f.write("# only comments\n\n")
            with self.assertRaises(ValueError):
                release.read_vgm_tag(empty)

            multi = os.path.join(d, "multi.txt")
            with open(multi, "w") as f:
                f.write("v1.0.0\nv1.0.1\n")
            with self.assertRaises(ValueError):
                release.read_vgm_tag(multi)

            spaced = os.path.join(d, "spaced.txt")
            with open(spaced, "w") as f:
                f.write("v1.0.0 extra\n")
            with self.assertRaises(ValueError):
                release.read_vgm_tag(spaced)

    def test_cli_vgm_tag_subcommand(self):
        script = os.path.join(ROOT, ".github", "workflow_data", "release.py")
        tag_file = os.path.join(ROOT, ".github", "workflow_data", "vgm_tag.txt")
        res = subprocess.run(
            [sys.executable, "-I", script, "vgm-tag", "--file", tag_file],
            capture_output=True,
            text=True,
            check=True,
        )
        self.assertEqual(res.stdout.strip(), release.read_vgm_tag(tag_file))

        with tempfile.TemporaryDirectory() as d:
            empty = os.path.join(d, "empty.txt")
            with open(empty, "w") as f:
                f.write("\n")
            fail = subprocess.run(
                [sys.executable, "-I", script, "vgm-tag", "--file", empty],
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(fail.returncode, 0)
            self.assertIn("does not specify a release tag", fail.stderr)

    def test_release_workflow_requires_vgm_uf2(self):
        workflow_path = os.path.join(ROOT, ".github", "workflows", "release.yml")
        with open(workflow_path, "r") as f:
            workflow = f.read()
        self.assertIn(".github/workflow_data/vgm_tag.txt", workflow)
        self.assertIn('cp "$vgm_uf2" "release-files/flipware-vgm-$TAG.uf2"', workflow)
        self.assertIn("release-files/flipware-vgm-*.uf2", workflow)
        self.assertNotIn("|| true", workflow)
        self.assertNotIn("sed -i '/flipware-vgm-/d'", workflow)

        template_path = os.path.join(ROOT, ".github", "workflow_data", "release.md")
        with open(template_path, "r") as f:
            template = f.read()
        self.assertIn("flipware-vgm-{VERSION_TAG}.uf2", template)


class VerifyCatalog(unittest.TestCase):
    def _write_valid_catalog(self, directory, tag="flpw-003", payload=b"\x7fELF-demo"):
        fap_path = os.path.join(directory, "demo.fap")
        with open(fap_path, "wb") as f:
            f.write(payload)
        catalog = {
            "schema_version": 1,
            "tag": tag,
            "api_version": "88.3",
            "sdk_asset": f"flipper-z-f7-sdk-{tag}.zip",
            "apps": [
                {
                    "id": "demo",
                    "file": "demo.fap",
                    "size": len(payload),
                    "sha256": hashlib.sha256(payload).hexdigest(),
                    "md5": hashlib.md5(payload).hexdigest(),
                }
            ],
        }
        with open(os.path.join(directory, "catalog.json"), "w", encoding="utf-8") as f:
            json.dump(catalog, f)
        return catalog

    def test_verify_catalog_succeeds_for_valid_artifact(self):
        with tempfile.TemporaryDirectory() as d:
            self._write_valid_catalog(d, tag="flpw-003")
            verified = release.verify_catalog(d, expected_tag="flpw-003")
            self.assertEqual(len(verified["apps"]), 1)

            script = os.path.join(ROOT, ".github", "workflow_data", "release.py")
            res = subprocess.run(
                [sys.executable, "-I", script, "verify-catalog", "--dir", d, "--tag", "flpw-003"],
                capture_output=True,
                text=True,
                check=True,
            )
            self.assertIn("Verified catalog.json (1 app(s))", res.stdout)

    def test_verify_catalog_rejects_tampered_or_empty_catalog(self):
        with tempfile.TemporaryDirectory() as d:
            with self.assertRaises(ValueError):
                release.verify_catalog(d)

            self._write_valid_catalog(d, tag="flpw-003")
            with self.assertRaises(ValueError):
                release.verify_catalog(d, expected_tag="flpw-004")

            # Tamper with .fap bytes
            with open(os.path.join(d, "demo.fap"), "wb") as f:
                f.write(b"\x7fELF-tampered")
            with self.assertRaises(ValueError):
                release.verify_catalog(d, expected_tag="flpw-003")

        with tempfile.TemporaryDirectory() as d:
            self._write_valid_catalog(d, tag="flpw-dev")
            # Add an unlisted .fap file
            with open(os.path.join(d, "extra.fap"), "wb") as f:
                f.write(b"\x7fELF-extra")
            with self.assertRaises(ValueError):
                release.verify_catalog(d, expected_tag="flpw-dev")

        with tempfile.TemporaryDirectory() as d:
            with open(os.path.join(d, "catalog.json"), "w", encoding="utf-8") as f:
                json.dump({"schema_version": 1, "tag": "flpw-dev", "apps": []}, f)
            with self.assertRaises(ValueError):
                release.verify_catalog(d, expected_tag="flpw-dev")


if __name__ == "__main__":
    unittest.main()
