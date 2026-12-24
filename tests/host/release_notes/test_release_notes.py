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
            release.release_notes_body(
                "## Unreleased\n\n## flpw-001 - d\n- a\n", "flpw-dev"
            ),
            "No unreleased changelog entries yet.",
        )
        with open(os.path.join(ROOT, ".github", "workflow_data", "release.md")) as f:
            template = f.read()
        sha = "a1b2c3d4e5f60718293a4b5c6d7e8f9012345678"
        notes = release.render_notes(
            template, "flpw-dev", "### Added\n- Dev change", commit=sha
        )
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
        self.assertIn("gh attestation verify", notes)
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
        self.assertIn("gh attestation verify", final)
        self.assertNotIn("flipware-vgm-flpw-001.uf2", final)
        self.assertIn(
            "Other files in this release:\n- [`flipper-z-f7-full-flpw-001.dfu`]",
            final,
        )
        self.assertIn("- changes {with braces}", final)
        self.assertNotIn("Release candidate", final)
        self.assertNotIn("{", final.replace("{with braces}", ""))

        final_with_vgm = release.render_notes(
            template, "flpw-001", "- changes {with braces}", include_vgm=True
        )
        self.assertIn(
            "releases/download/flpw-001/flipware-vgm-flpw-001.uf2", final_with_vgm
        )
        self.assertIn(
            "Other files in this release:\n- [`flipware-vgm-flpw-001.uf2`]",
            final_with_vgm,
        )
        self.assertNotIn("{", final_with_vgm.replace("{with braces}", ""))

        rc = release.render_notes(template, "flpw-001-rc1", "- x")
        self.assertTrue(rc.startswith("> **Release candidate.**"))
        self.assertNotIn("flipware-vgm-flpw-001-rc1.uf2", rc)
        self.assertIn(
            "https://lab.flipper.net/?url=https%3A%2F%2Fflipware-fw.dev%2Fapi%2Fdownload%2Fflpw-001-rc1%2Fflipper-z-f7-update-flpw-001-rc1.tgz&channel=release-candidate&version=flpw-001-rc1",
            rc,
        )
        for text in (final, final_with_vgm, rc):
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
                without_vgm = f.read()
            self.assertIn("- x", without_vgm)
            self.assertNotIn("flipware-vgm-flpw-001-rc1.uf2", without_vgm)

            self.assertEqual(
                subprocess.run(
                    cmd + ["flpw-001-rc1", "--include-vgm"], capture_output=True
                ).returncode,
                0,
            )
            with open(out) as f:
                with_vgm = f.read()
            self.assertIn(
                "releases/download/flpw-001-rc1/flipware-vgm-flpw-001-rc1.uf2",
                with_vgm,
            )


class BuildWorkflow(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(os.path.join(ROOT, ".github", "workflows", "build.yml")) as f:
            cls.build_yml = f.read()
        with open(os.path.join(ROOT, ".github", "workflows", "hostauth.yml")) as f:
            cls.hostauth_yml = f.read()

    def test_dev_release_decoupled_from_hostauth(self):
        self.assertNotIn("\n  hostauth-changes:\n", self.build_yml)
        self.assertNotIn("\n  hostauth:\n", self.build_yml)

        # Tagged flpw-* releases still invoke hostauth.yml via workflow_call.
        ha_rel_idx = self.build_yml.index("\n  hostauth-release:\n")
        rel_idx = self.build_yml.index("\n  release:\n")
        ha_rel_job = self.build_yml[ha_rel_idx:rel_idx]
        self.assertIn("startsWith(github.ref, 'refs/tags/flpw-')", ha_rel_job)
        self.assertIn("github.ref != 'refs/tags/flpw-dev'", ha_rel_job)
        self.assertIn("uses: ./.github/workflows/hostauth.yml", ha_rel_job)
        self.assertIn("secrets: inherit", ha_rel_job)

        emu_idx = self.build_yml.index("\n  emulator-image:\n")
        self.assertIn(
            "needs: [build, hostauth-release, catalog-build]",
            self.build_yml[rel_idx:emu_idx],
        )

        # dev-release does not depend on hostauth and serializes flpw-dev mutations.
        dev_idx = self.build_yml.index("\n  dev-release:\n")
        dev_job = self.build_yml[dev_idx:]
        self.assertIn("needs: [build, emulator, catalog-build]", dev_job)
        self.assertIn("group: flpw-dev-publish", dev_job)
        self.assertIn("cancel-in-progress: false", dev_job)
        self.assertIn("uses: ./.github/actions/package-release", dev_job)
        self.assertIn("tag: flpw-dev", dev_job)
        self.assertIn("artifact_suffix: ${{ needs.build.outputs.suffix }}", dev_job)
        self.assertIn("commit: ${{ github.sha }}", dev_job)
        self.assertIn('include_vgm: "false"', dev_job)
        self.assertIn('include_hostauth: "false"', dev_job)
        self.assertIn("gh_token: ${{ github.token }}", dev_job)
        self.assertNotIn("release.py sums", dev_job)

        action_path = os.path.join(
            ROOT, ".github", "actions", "package-release", "action.yml"
        )
        with open(action_path) as f:
            action = f.read()
        self.assertIn("include_hostauth:", action)
        self.assertIn('default: "true"', action)
        self.assertIn('--name "flipware-auth-$os_name"', action)
        self.assertIn("reused-hostauth", action)
        self.assertIn("verify-catalog", action)
        self.assertNotIn("pip install", action)
        for archive in (
            "flipware-auth-macos.tar.gz",
            "flipware-auth-windows.zip",
            "flipware-auth-linux.tar.gz",
        ):
            self.assertIn(f'"{archive}"', action)
        self.assertEqual(
            action.count("release.py sums --out release-files/SHA256SUMS"), 1
        )
        self.assertIn("release-files/flipper-z-f7-*", action)
        self.assertIn("release-files/flipper-z-any-*", action)
        self.assertIn("release-files/flipware-auth-*", action)
        self.assertIn("reused-hostauth/flipware-auth-*", action)
        self.assertIn("(cd release-files && sha256sum --check SHA256SUMS)", action)
        self.assertIn("Files in release-files/ missing from SHA256SUMS:", action)

    def test_hostauth_workflow_triggers_concurrency_and_publish(self):
        jobs_idx = self.hostauth_yml.index("\njobs:\n")
        top_section = self.hostauth_yml[:jobs_idx]
        self.assertIn("permissions:\n  contents: read\n", top_section)
        self.assertNotIn("id-token: write", top_section)
        self.assertNotIn("attestations: write", top_section)
        self.assertIn(
            "group: Hostauth-${{ github.event.pull_request.number || github.ref }}",
            top_section,
        )
        self.assertIn(
            "cancel-in-progress: ${{ github.event_name == 'pull_request' }}",
            top_section,
        )
        for path in (
            "scripts/hostauth-mac/**",
            "scripts/hostauth-fido2/**",
            ".github/workflows/hostauth.yml",
            ".github/workflow_data/hostauth-requirements-*.txt",
        ):
            self.assertEqual(top_section.count(path), 2, path)
        self.assertNotIn(".github/workflows/build.yml", top_section)
        self.assertIn("workflow_dispatch:", top_section)
        self.assertIn("workflow_call:", top_section)

        pub_idx = self.hostauth_yml.index("\n  publish-dev-hostauth:\n")
        pub_job = self.hostauth_yml[pub_idx:]
        self.assertIn("needs: hostauth", pub_job)
        self.assertIn("github.event_name == 'push'", pub_job)
        self.assertIn("github.event_name == 'workflow_dispatch'", pub_job)
        self.assertIn("github.ref == 'refs/heads/dev'", pub_job)
        self.assertIn("group: flpw-dev-publish", pub_job)
        self.assertIn("cancel-in-progress: false", pub_job)
        self.assertIn("contents: write", pub_job)
        self.assertIn("id-token: write", pub_job)
        self.assertIn("attestations: write", pub_job)
        self.assertRegex(
            pub_job,
            r"uses: actions/attest-build-provenance@[0-9a-f]{40}\b",
        )
        sums_idx = pub_job.index('name: "Refresh SHA256SUMS for flpw-dev"')
        attest_idx = pub_job.index('name: "Attest build provenance"')
        upload_idx = pub_job.index(
            'name: "Upload hostauth archives and SHA256SUMS to flpw-dev"'
        )
        self.assertLess(sums_idx, attest_idx)
        self.assertLess(attest_idx, upload_idx)
        attest_step = pub_job[attest_idx:upload_idx]
        self.assertIn('subject-path: "hostauth-files/*"', attest_step)

    def test_attestation_permissions_and_dev_release_step(self):
        # Top-level workflow permissions stay contents: read.
        jobs_idx = self.build_yml.index("\njobs:\n")
        top_section = self.build_yml[:jobs_idx]
        self.assertIn("permissions:\n  contents: read\n", top_section)
        self.assertNotIn("id-token: write", top_section)
        self.assertNotIn("attestations: write", top_section)

        # Caller job for reusable release.yml grants attestation permissions.
        release_idx = self.build_yml.index("\n  release:\n")
        emulator_idx = self.build_yml.index("\n  emulator:\n")
        release_caller = self.build_yml[release_idx:emulator_idx]
        self.assertIn("contents: write", release_caller)
        self.assertIn("actions: read", release_caller)
        self.assertIn("id-token: write", release_caller)
        self.assertIn("attestations: write", release_caller)

        # Rolling dev-release job grants attestation permissions and attests release-files/*
        # using a 40-character SHA-pinned actions/attest-build-provenance step after SHA256SUMS.
        dev_idx = self.build_yml.index("\n  dev-release:\n")
        dev_job = self.build_yml[dev_idx:]
        self.assertIn("id-token: write", dev_job)
        self.assertIn("attestations: write", dev_job)
        self.assertRegex(
            dev_job,
            r"uses: actions/attest-build-provenance@[0-9a-f]{40}\b",
        )
        sums_idx = dev_job.index('name: "Package dev release assets"')
        attest_idx = dev_job.index('name: "Attest build provenance"')
        publish_idx = dev_job.index('name: "Publish rolling flpw-dev pre-release"')
        self.assertLess(sums_idx, attest_idx)
        self.assertLess(attest_idx, publish_idx)
        attest_step = dev_job[attest_idx:publish_idx]
        self.assertIn('subject-path: "release-files/*"', attest_step)

    def test_hostauth_macos_signing_notarization_and_cleanup(self):
        hostauth_idx = self.hostauth_yml.index("\n  hostauth:\n")
        publish_idx = self.hostauth_yml.index("\n  publish-dev-hostauth:\n")
        job = self.hostauth_yml[hostauth_idx:publish_idx]

        sign_idx = job.index('name: "Sign and notarize macOS flipware-auth"')
        cleanup_idx = job.index(
            'name: "Clean up macOS signing keychain and certificate"'
        )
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

        smoke_step = job[
            smoke_idx : job.index('name: "Build standalone Linux flipware-auth"')
        ]
        self.assertIn("dist/hostauth/bin/flipware-auth --help", smoke_step)
        self.assertIn("dist/hostauth/bin/flipware-auth selftest", smoke_step)
        self.assertIn("flipware-auth-macos.tar.gz", smoke_step)

    def test_hostauth_windows_signing_and_cleanup(self):
        hostauth_idx = self.hostauth_yml.index("\n  hostauth:\n")
        publish_idx = self.hostauth_yml.index("\n  publish-dev-hostauth:\n")
        job = self.hostauth_yml[hostauth_idx:publish_idx]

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
        self.assertIn(
            "$signtool sign /fd SHA256 /tr $timestampUrl /td SHA256", sign_step
        )
        self.assertIn(
            "$signtool verify /pa /v dist\\hostauth\\bin\\flipware-auth.exe", sign_step
        )

        cleanup_step = job[cleanup_idx:smoke_idx]
        self.assertIn("if: always() && matrix.os_name == 'windows'", cleanup_step)
        self.assertIn("flipware-sign.pfx", cleanup_step)

        smoke_step = job[smoke_idx : job.index('name: "Upload hostauth archive"')]
        self.assertIn("dist\\hostauth\\bin\\flipware-auth.exe --help", smoke_step)
        self.assertIn("dist\\hostauth\\bin\\flipware-auth.exe selftest", smoke_step)
        self.assertIn("flipware-auth-windows.zip", smoke_step)


class VgmTagPin(unittest.TestCase):
    SAMPLE_SHA256 = "a" * 64
    ZERO_SHA256 = "0" * 64

    def test_reads_repo_vgm_tag_file(self):
        tag_file = os.path.join(ROOT, ".github", "workflow_data", "vgm_tag.txt")
        tag, digest = release.read_vgm_pin(tag_file)
        if tag is None:
            self.assertIsNone(digest)
            self.assertIsNone(release.read_vgm_tag(tag_file))
            self.assertIsNone(release.read_vgm_sha256(tag_file))
        else:
            self.assertRegex(tag, r"^[A-Za-z0-9._-]+$")
            self.assertRegex(digest, r"^[0-9a-f]{64}$")
            self.assertNotEqual(digest, self.ZERO_SHA256)
            self.assertEqual(release.read_vgm_tag(tag_file), tag)
            self.assertEqual(release.read_vgm_sha256(tag_file), digest)

    def test_rejects_all_zero_sha256_digest(self):
        with self.assertRaisesRegex(ValueError, "all-zero"):
            release.validate_sha256(self.ZERO_SHA256)

    def test_supports_explicit_none_sentinel(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "vgm_tag.txt")
            with open(p, "w") as f:
                f.write("# unconfigured\n\n  none  # waiting for VGM release\n")
            self.assertEqual(release.read_vgm_pin(p), (None, None))
            self.assertIsNone(release.read_vgm_tag(p))
            self.assertIsNone(release.read_vgm_sha256(p))

    def test_ignores_comments_and_blank_lines(self):
        upper_sha = "ABCDEF0123456789" * 4
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "vgm_tag.txt")
            with open(p, "w") as f:
                f.write(f"# comment\n\n  v1.2.3   {upper_sha}  # inline comment\n")
            self.assertEqual(release.read_vgm_pin(p), ("v1.2.3", upper_sha.lower()))
            self.assertEqual(release.read_vgm_tag(p), "v1.2.3")
            self.assertEqual(release.read_vgm_sha256(p), upper_sha.lower())

    def test_rejects_missing_empty_or_malformed_pin_files(self):
        with tempfile.TemporaryDirectory() as d:
            missing = os.path.join(d, "missing.txt")
            with self.assertRaises(ValueError):
                release.read_vgm_pin(missing)

            bad_cases = {
                "empty.txt": "# only comments\n\n",
                "tag_only.txt": "v1.0.0\n",
                "short_hash.txt": "v1.0.0 abcdef\n",
                "long_hash.txt": f"v1.0.0 {'a' * 65}\n",
                "non_hex.txt": f"v1.0.0 {'g' * 64}\n",
                "all_zero_hash.txt": f"v1.0.0 {self.ZERO_SHA256}\n",
                "none_with_hash.txt": f"none {self.SAMPLE_SHA256}\n",
                "none_extra.txt": "none extra\n",
                "none_uppercase.txt": "NONE\n",
                "multi_none.txt": "none\nnone\n",
                "extra_token.txt": f"v1.0.0 {self.SAMPLE_SHA256} extra\n",
                "multi.txt": (
                    f"v1.0.0 {self.SAMPLE_SHA256}\n" f"v1.0.1 {self.SAMPLE_SHA256}\n"
                ),
                "bad_tag.txt": f"v1.0.0/bad {self.SAMPLE_SHA256}\n",
            }
            for name, content in bad_cases.items():
                path = os.path.join(d, name)
                with open(path, "w") as f:
                    f.write(content)
                with self.assertRaises(ValueError, msg=name):
                    release.read_vgm_pin(path)
                with self.assertRaises(ValueError, msg=name):
                    release.read_vgm_tag(path)

    def test_verify_sha256_accepts_match_and_rejects_mismatch(self):
        with tempfile.TemporaryDirectory() as d:
            uf2 = os.path.join(d, "vgm.uf2")
            payload = b"UF2-vgm-firmware-payload"
            with open(uf2, "wb") as f:
                f.write(payload)
            expected = hashlib.sha256(payload).hexdigest()

            self.assertEqual(release.verify_sha256(uf2, expected), expected)
            self.assertEqual(release.verify_sha256(uf2, expected.upper()), expected)

            # Flip a single hex character in the expected digest.
            flipped_first = "0" if expected[0] != "0" else "1"
            tampered = flipped_first + expected[1:]
            with self.assertRaises(ValueError):
                release.verify_sha256(uf2, tampered)

            with self.assertRaises(ValueError):
                release.verify_sha256(uf2, self.ZERO_SHA256)

            with self.assertRaises(ValueError):
                release.verify_sha256(uf2, "not-a-sha256")

            with self.assertRaises(ValueError):
                release.verify_sha256(os.path.join(d, "missing.uf2"), expected)

    def test_cli_vgm_pin_and_verify_subcommands(self):
        script = os.path.join(ROOT, ".github", "workflow_data", "release.py")
        tag_file = os.path.join(ROOT, ".github", "workflow_data", "vgm_tag.txt")
        repo_tag, repo_sha = release.read_vgm_pin(tag_file)
        res_tag = subprocess.run(
            [sys.executable, "-I", script, "vgm-tag", "--file", tag_file],
            capture_output=True,
            text=True,
            check=True,
        )
        self.assertEqual(
            res_tag.stdout.strip(),
            repo_tag if repo_tag is not None else release.VGM_UNCONFIGURED_SENTINEL,
        )

        res_sha = subprocess.run(
            [sys.executable, "-I", script, "vgm-sha256", "--file", tag_file],
            capture_output=True,
            text=True,
        )
        if repo_sha is None:
            self.assertNotEqual(res_sha.returncode, 0)
            self.assertIn("none", res_sha.stderr)
        else:
            self.assertEqual(res_sha.returncode, 0, res_sha.stderr)
            self.assertEqual(res_sha.stdout.strip(), repo_sha)

        with tempfile.TemporaryDirectory() as d:
            pinned = os.path.join(d, "pinned.txt")
            with open(pinned, "w") as f:
                f.write(f"v1.2.3 {self.SAMPLE_SHA256.upper()}\n")
            pin_tag = subprocess.run(
                [sys.executable, "-I", script, "vgm-tag", "--file", pinned],
                capture_output=True,
                text=True,
                check=True,
            )
            self.assertEqual(pin_tag.stdout.strip(), "v1.2.3")
            pin_sha = subprocess.run(
                [sys.executable, "-I", script, "vgm-sha256", "--file", pinned],
                capture_output=True,
                text=True,
                check=True,
            )
            self.assertEqual(pin_sha.stdout.strip(), self.SAMPLE_SHA256)

            unconfigured = os.path.join(d, "none.txt")
            with open(unconfigured, "w") as f:
                f.write("none\n")
            none_tag = subprocess.run(
                [sys.executable, "-I", script, "vgm-tag", "--file", unconfigured],
                capture_output=True,
                text=True,
                check=True,
            )
            self.assertEqual(none_tag.stdout.strip(), "none")
            none_sha = subprocess.run(
                [sys.executable, "-I", script, "vgm-sha256", "--file", unconfigured],
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(none_sha.returncode, 0)

            placeholder = os.path.join(d, "placeholder.txt")
            with open(placeholder, "w") as f:
                f.write(f"v1.0.0 {self.ZERO_SHA256}\n")
            fail_placeholder = subprocess.run(
                [sys.executable, "-I", script, "vgm-tag", "--file", placeholder],
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(fail_placeholder.returncode, 0)
            self.assertIn("all-zero", fail_placeholder.stderr)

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

            tag_only = os.path.join(d, "tag_only.txt")
            with open(tag_only, "w") as f:
                f.write("v1.0.0\n")
            fail_missing_hash = subprocess.run(
                [sys.executable, "-I", script, "vgm-sha256", "--file", tag_only],
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(fail_missing_hash.returncode, 0)

            uf2 = os.path.join(d, "vgm.uf2")
            with open(uf2, "wb") as f:
                f.write(b"vgm-binary")
            expected = hashlib.sha256(b"vgm-binary").hexdigest()
            ok = subprocess.run(
                [
                    sys.executable,
                    "-I",
                    script,
                    "verify-sha256",
                    "--expected",
                    expected,
                    uf2,
                ],
                capture_output=True,
                text=True,
            )
            self.assertEqual(ok.returncode, 0, ok.stderr)

            wrong = ("0" if expected[0] != "0" else "1") + expected[1:]
            bad = subprocess.run(
                [
                    sys.executable,
                    "-I",
                    script,
                    "verify-sha256",
                    "--expected",
                    wrong,
                    uf2,
                ],
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(bad.returncode, 0)
            self.assertIn("SHA-256 mismatch", bad.stderr)

            bad_zero = subprocess.run(
                [
                    sys.executable,
                    "-I",
                    script,
                    "verify-sha256",
                    "--expected",
                    self.ZERO_SHA256,
                    uf2,
                ],
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(bad_zero.returncode, 0)
            self.assertIn("all-zero", bad_zero.stderr)

    def test_release_workflow_requires_vgm_uf2_and_attestations(self):
        workflow_path = os.path.join(ROOT, ".github", "workflows", "release.yml")
        with open(workflow_path, "r") as f:
            workflow = f.read()
        # Top-level permissions stay contents: read.
        jobs_idx = workflow.index("\njobs:\n")
        top_section = workflow[:jobs_idx]
        self.assertIn("permissions:\n  contents: read\n", top_section)
        self.assertNotIn("id-token: write", top_section)
        self.assertNotIn("attestations: write", top_section)

        # Release job grants attestation permissions and delegates packaging to action.yml.
        job_section = workflow[jobs_idx:]
        self.assertIn("id-token: write", job_section)
        self.assertIn("attestations: write", job_section)
        self.assertIn("uses: ./.github/actions/package-release", workflow)
        self.assertIn('include_vgm: "true"', workflow)
        self.assertIn("vgm_repo:", workflow)
        self.assertIn("vgm_tag:", workflow)
        self.assertIn("vgm_sha256:", workflow)
        self.assertIn("VGM_SHA256: ${{ inputs.vgm_sha256 }}", workflow)
        self.assertIn("gh_token: ${{ github.token }}", workflow)
        self.assertNotIn("|| true", workflow)
        self.assertNotIn("sed -i '/flipware-vgm-/d'", workflow)

        # Composite action enforces VGM tag + SHA-256 pin, explicit 'none' gate, and override rules.
        action_path = os.path.join(
            ROOT, ".github", "actions", "package-release", "action.yml"
        )
        with open(action_path, "r") as f:
            action = f.read()
        self.assertIn("vgm_sha256:", action)
        self.assertIn("VGM_SHA256: ${{ inputs.vgm_sha256 }}", action)
        self.assertIn(".github/workflow_data/vgm_tag.txt", action)
        self.assertIn("vgm-tag --file .github/workflow_data/vgm_tag.txt", action)
        self.assertIn("vgm-sha256 --file .github/workflow_data/vgm_tag.txt", action)
        none_idx = action.index('if [ "$vgm_tag" = "none" ] ; then')
        download_idx = action.index('gh release download "$vgm_tag"')
        self.assertLess(none_idx, download_idx)
        self.assertIn("::notice::VGM firmware bundling is unconfigured", action)
        verify_idx = action.index('verify-sha256 --expected "$vgm_sha256" "$vgm_uf2"')
        copy_idx = action.index('cp "$vgm_uf2" "release-files/flipware-vgm-$TAG.uf2"')
        self.assertLess(verify_idx, copy_idx)
        notes_idx = action.index('name: "Write release notes"')
        self.assertLess(copy_idx, notes_idx)
        self.assertIn('if [ -f "release-files/flipware-vgm-$TAG.uf2" ] ; then', action)
        self.assertIn("notes_args+=(--include-vgm)", action)
        self.assertIn("release-files/flipware-vgm-*.uf2", action)
        self.assertNotIn("|| true", action)
        self.assertNotIn("sed -i '/flipware-vgm-/d'", action)

        # SHA-pinned actions/attest-build-provenance step runs after packaging and before publish.
        self.assertRegex(
            job_section,
            r"uses: actions/attest-build-provenance@[0-9a-f]{40}\b",
        )
        pkg_idx = job_section.index('name: "Package release assets"')
        attest_idx = job_section.index('name: "Attest build provenance"')
        publish_idx = job_section.index('name: "Publish the release"')
        self.assertLess(pkg_idx, attest_idx)
        self.assertLess(attest_idx, publish_idx)
        attest_step = job_section[attest_idx:publish_idx]
        self.assertIn('subject-path: "release-files/*"', attest_step)

        template_path = os.path.join(ROOT, ".github", "workflow_data", "release.md")
        with open(template_path, "r") as f:
            template = f.read()
        self.assertIn("{VGM_ASSET_NOTE}", template)
        self.assertNotIn("flipware-vgm-{VERSION_TAG}.uf2", template)
        self.assertIn("gh attestation verify", template)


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
                [
                    sys.executable,
                    "-I",
                    script,
                    "verify-catalog",
                    "--dir",
                    d,
                    "--tag",
                    "flpw-003",
                ],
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
