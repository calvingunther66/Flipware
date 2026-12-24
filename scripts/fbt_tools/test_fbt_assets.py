"""Unit tests for scripts/fbt_tools/fbt_assets.py."""

import contextlib
import io
import os
import subprocess
import sys
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock

REPO_ROOT = Path(__file__).resolve().parents[2]
SCRIPTS_DIR = str(REPO_ROOT / "scripts")
if SCRIPTS_DIR not in sys.path:
    sys.path.insert(0, SCRIPTS_DIR)


def _install_test_stubs():
    """Install minimal SCons and ansi stubs when running outside fbt's Python."""
    try:
        import ansi.color  # noqa: F401
    except ModuleNotFoundError:
        ansi_mod = types.ModuleType("ansi")
        color_mod = types.ModuleType("ansi.color")

        class _FgStub:
            @staticmethod
            def _identity(text):
                return text

            boldred = staticmethod(_identity)
            red = staticmethod(_identity)
            yellow = staticmethod(_identity)
            green = staticmethod(_identity)

        color_mod.fg = _FgStub()
        ansi_mod.color = color_mod
        sys.modules["ansi"] = ansi_mod
        sys.modules["ansi.color"] = color_mod

    try:
        import SCons.Errors  # noqa: F401
    except ModuleNotFoundError:
        scons_mod = types.ModuleType("SCons")
        action_mod = types.ModuleType("SCons.Action")
        builder_mod = types.ModuleType("SCons.Builder")
        errors_mod = types.ModuleType("SCons.Errors")

        class StopError(Exception):
            pass

        action_mod.Action = object
        builder_mod.Builder = object
        errors_mod.StopError = StopError

        scons_mod.Action = action_mod
        scons_mod.Builder = builder_mod
        scons_mod.Errors = errors_mod

        for name, mod in (
            ("SCons", scons_mod),
            ("SCons.Action", action_mod),
            ("SCons.Builder", builder_mod),
            ("SCons.Errors", errors_mod),
        ):
            sys.modules[name] = mod


_install_test_stubs()

from SCons.Errors import StopError  # noqa: E402
from fbt_tools import fbt_assets  # noqa: E402


class _FakeDirNode:
    def __init__(self, path: str):
        self.abspath = os.path.abspath(path)


class _FakeSourceNode:
    def __init__(self, dir_path: str):
        self.dir = _FakeDirNode(dir_path)


def _git_env():
    env = os.environ.copy()
    env.update(
        {
            "GIT_AUTHOR_NAME": "Flipware Test",
            "GIT_AUTHOR_EMAIL": "test@example.com",
            "GIT_COMMITTER_NAME": "Flipware Test",
            "GIT_COMMITTER_EMAIL": "test@example.com",
        }
    )
    return env


class TestProtoVerGenerator(unittest.TestCase):
    def test_local_tag_hit_skips_fetch(self):
        with tempfile.TemporaryDirectory() as tmp:
            target_path = Path(tmp) / "protobuf_version.h"
            src_dir = Path(tmp) / "protobuf"
            src_dir.mkdir()
            calls = []

            def fake_invoke_git(args, source_dir):
                calls.append((list(args), source_dir))
                return "0.24"

            buf = io.StringIO()
            with (
                mock.patch.object(
                    fbt_assets, "__invoke_git", side_effect=fake_invoke_git
                ),
                contextlib.redirect_stdout(buf),
            ):
                fbt_assets._proto_ver_generator(
                    [target_path], [_FakeSourceNode(str(src_dir))], None
                )

            self.assertEqual(
                calls,
                [(["describe", "--tags", "--abbrev=0"], str(src_dir.resolve()))],
            )
            self.assertEqual(buf.getvalue(), "")
            self.assertEqual(
                target_path.read_text(),
                "#pragma once\n"
                "#define PROTOBUF_MAJOR_VERSION 0\n"
                "#define PROTOBUF_MINOR_VERSION 24\n",
            )

    def test_tagless_full_clone_falls_back_to_fetch(self):
        with tempfile.TemporaryDirectory() as tmp:
            target_path = Path(tmp) / "protobuf_version.h"
            src_dir = Path(tmp) / "protobuf"
            src_dir.mkdir()
            calls = []
            fetched = False

            def fake_invoke_git(args, source_dir):
                nonlocal fetched
                calls.append(list(args))
                if args == ["describe", "--tags", "--abbrev=0"]:
                    if not fetched:
                        raise subprocess.CalledProcessError(128, ["git", *args])
                    return "0.25"
                if args == ["fetch", "--tags"]:
                    fetched = True
                    return ""
                raise AssertionError(f"Unexpected git args: {args}")

            buf = io.StringIO()
            with (
                mock.patch.object(
                    fbt_assets, "__invoke_git", side_effect=fake_invoke_git
                ),
                contextlib.redirect_stdout(buf),
            ):
                fbt_assets._proto_ver_generator(
                    [target_path], [_FakeSourceNode(str(src_dir))], None
                )

            self.assertEqual(
                calls,
                [
                    ["describe", "--tags", "--abbrev=0"],
                    ["fetch", "--tags"],
                    ["describe", "--tags", "--abbrev=0"],
                ],
            )
            self.assertEqual(buf.getvalue(), "")
            self.assertEqual(
                target_path.read_text(),
                "#pragma once\n"
                "#define PROTOBUF_MAJOR_VERSION 0\n"
                "#define PROTOBUF_MINOR_VERSION 25\n",
            )

    def test_shallow_clone_falls_back_to_unshallow(self):
        with tempfile.TemporaryDirectory() as tmp:
            target_path = Path(tmp) / "protobuf_version.h"
            src_dir = Path(tmp) / "protobuf"
            src_dir.mkdir()
            calls = []
            unshallowed = False

            def fake_invoke_git(args, source_dir):
                nonlocal unshallowed
                calls.append(list(args))
                if args == ["describe", "--tags", "--abbrev=0"]:
                    if not unshallowed:
                        raise subprocess.CalledProcessError(128, ["git", *args])
                    return "1.3"
                if args == ["fetch", "--tags"]:
                    return ""
                if args == ["fetch", "--tags", "--unshallow"]:
                    unshallowed = True
                    return ""
                raise AssertionError(f"Unexpected git args: {args}")

            buf = io.StringIO()
            with (
                mock.patch.object(
                    fbt_assets, "__invoke_git", side_effect=fake_invoke_git
                ),
                contextlib.redirect_stdout(buf),
            ):
                fbt_assets._proto_ver_generator(
                    [target_path], [_FakeSourceNode(str(src_dir))], None
                )

            self.assertEqual(
                calls,
                [
                    ["describe", "--tags", "--abbrev=0"],
                    ["fetch", "--tags"],
                    ["describe", "--tags", "--abbrev=0"],
                    ["fetch", "--tags", "--unshallow"],
                    ["describe", "--tags", "--abbrev=0"],
                ],
            )
            self.assertEqual(buf.getvalue(), "")
            self.assertEqual(
                target_path.read_text(),
                "#pragma once\n"
                "#define PROTOBUF_MAJOR_VERSION 1\n"
                "#define PROTOBUF_MINOR_VERSION 3\n",
            )

    def test_total_failure_raises_stop_error(self):
        with tempfile.TemporaryDirectory() as tmp:
            target_path = Path(tmp) / "protobuf_version.h"
            src_dir = Path(tmp) / "protobuf"
            src_dir.mkdir()
            calls = []

            def fake_invoke_git(args, source_dir):
                calls.append(list(args))
                raise subprocess.CalledProcessError(128, ["git", *args])

            buf = io.StringIO()
            with (
                mock.patch.object(
                    fbt_assets, "__invoke_git", side_effect=fake_invoke_git
                ),
                contextlib.redirect_stdout(buf),
            ):
                with self.assertRaisesRegex(
                    StopError, "Failed to process git tags for protobuf versioning"
                ):
                    fbt_assets._proto_ver_generator(
                        [target_path], [_FakeSourceNode(str(src_dir))], None
                    )

            self.assertEqual(
                calls,
                [
                    ["describe", "--tags", "--abbrev=0"],
                    ["fetch", "--tags"],
                    ["describe", "--tags", "--abbrev=0"],
                    ["fetch", "--tags", "--unshallow"],
                    ["describe", "--tags", "--abbrev=0"],
                ],
            )
            self.assertEqual(buf.getvalue().count("Git: fetch failed"), 2)
            self.assertFalse(target_path.exists())


class TestProtoVerGeneratorRealGit(unittest.TestCase):
    def _create_tagged_upstream(self, repo_path: Path):
        env = _git_env()
        repo_path.mkdir(parents=True)
        subprocess.run(["git", "init", "-q"], cwd=repo_path, check=True, env=env)
        (repo_path / "Changelog").write_text("0.24\n")
        subprocess.run(["git", "add", "Changelog"], cwd=repo_path, check=True, env=env)
        subprocess.run(
            ["git", "commit", "-q", "-m", "v0.24"], cwd=repo_path, check=True, env=env
        )
        subprocess.run(["git", "tag", "0.24"], cwd=repo_path, check=True, env=env)
        (repo_path / "Changelog").write_text("0.24\nextra\n")
        subprocess.run(["git", "add", "Changelog"], cwd=repo_path, check=True, env=env)
        subprocess.run(
            ["git", "commit", "-q", "-m", "follow-up"],
            cwd=repo_path,
            check=True,
            env=env,
        )

    def test_tagged_repo_with_unreachable_remote_runs_single_git_call(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp) / "proto"
            self._create_tagged_upstream(repo)
            subprocess.run(
                ["git", "remote", "add", "origin", "file:///nonexistent/proto.git"],
                cwd=repo,
                check=True,
                env=_git_env(),
            )
            target_path = Path(tmp) / "protobuf_version.h"

            real_check_output = subprocess.check_output
            invocations = []

            def spy_check_output(cmd, *args, **kwargs):
                invocations.append(list(cmd))
                return real_check_output(cmd, *args, **kwargs)

            buf = io.StringIO()
            with (
                mock.patch.object(
                    subprocess, "check_output", side_effect=spy_check_output
                ),
                contextlib.redirect_stdout(buf),
            ):
                fbt_assets._proto_ver_generator(
                    [target_path], [_FakeSourceNode(str(repo))], None
                )

            self.assertEqual(invocations, [["git", "describe", "--tags", "--abbrev=0"]])
            self.assertEqual(buf.getvalue(), "")
            self.assertEqual(
                target_path.read_text(),
                "#pragma once\n"
                "#define PROTOBUF_MAJOR_VERSION 0\n"
                "#define PROTOBUF_MINOR_VERSION 24\n",
            )

    def test_tagless_clone_recovers_via_fetch(self):
        with tempfile.TemporaryDirectory() as tmp:
            upstream = Path(tmp) / "upstream"
            self._create_tagged_upstream(upstream)
            clone = Path(tmp) / "clone"
            subprocess.run(
                ["git", "clone", "-q", "--no-tags", f"file://{upstream}", str(clone)],
                check=True,
                env=_git_env(),
            )
            target_path = Path(tmp) / "protobuf_version.h"

            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                fbt_assets._proto_ver_generator(
                    [target_path], [_FakeSourceNode(str(clone))], None
                )

            self.assertEqual(buf.getvalue(), "")
            self.assertEqual(
                target_path.read_text(),
                "#pragma once\n"
                "#define PROTOBUF_MAJOR_VERSION 0\n"
                "#define PROTOBUF_MINOR_VERSION 24\n",
            )

    def test_shallow_clone_recovers_via_unshallow(self):
        with tempfile.TemporaryDirectory() as tmp:
            upstream = Path(tmp) / "upstream"
            self._create_tagged_upstream(upstream)
            clone = Path(tmp) / "shallow"
            subprocess.run(
                [
                    "git",
                    "clone",
                    "-q",
                    "--depth",
                    "1",
                    "--no-tags",
                    f"file://{upstream}",
                    str(clone),
                ],
                check=True,
                env=_git_env(),
            )
            target_path = Path(tmp) / "protobuf_version.h"

            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                fbt_assets._proto_ver_generator(
                    [target_path], [_FakeSourceNode(str(clone))], None
                )

            self.assertEqual(buf.getvalue(), "")
            self.assertEqual(
                target_path.read_text(),
                "#pragma once\n"
                "#define PROTOBUF_MAJOR_VERSION 0\n"
                "#define PROTOBUF_MINOR_VERSION 24\n",
            )


if __name__ == "__main__":
    unittest.main()
