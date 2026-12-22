#!/usr/bin/env python3
"""Unit tests for scripts/get_env.py and build.yml shell expansion hardening."""

import argparse
import importlib.util
import io
import json
import os
import unittest
import urllib.error
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[3]
SPEC = importlib.util.spec_from_file_location(
    "get_env", ROOT / "scripts" / "get_env.py"
)
get_env = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(get_env)


def parse_github_file(content: str) -> dict[str, str]:
    """Parse GitHub Actions multiline heredoc key/value file format."""
    lines = content.splitlines()
    result = {}
    i = 0
    while i < len(lines):
        header = lines[i]
        if "<<" not in header:
            raise AssertionError(f"Expected heredoc header, got: {header!r}")
        name, delimiter = header.split("<<", 1)
        if not delimiter:
            raise AssertionError(f"Empty delimiter for {name!r}")
        i += 1
        value_lines = []
        while i < len(lines) and lines[i] != delimiter:
            value_lines.append(lines[i])
            i += 1
        if i >= len(lines):
            raise AssertionError(
                f"Missing closing delimiter {delimiter!r} for {name!r}"
            )
        result[name] = "\n".join(value_lines)
        i += 1
    return result


class TestGetEnvHeredoc(unittest.TestCase):
    def test_add_set_output_var_uses_heredoc_for_multiline_value(self):
        buf = io.StringIO()
        payload = "feat/branch\ninjected_output=pwned\n<<EOF"
        get_env.add_set_output_var("branch_name", payload, buf)

        parsed = parse_github_file(buf.getvalue())
        self.assertEqual(parsed, {"branch_name": payload})

    def test_add_env_shares_heredoc_and_handles_int(self):
        buf = io.StringIO()
        get_env.add_env("PULL_ID", 42, buf)
        get_env.add_env("BRANCH_NAME", "line1\nEVIL=1", buf)

        parsed = parse_github_file(buf.getvalue())
        self.assertEqual(parsed, {"PULL_ID": "42", "BRANCH_NAME": "line1\nEVIL=1"})

    def test_none_value_converts_to_empty_string(self):
        buf = io.StringIO()
        get_env.add_set_output_var("default_target", None, buf)

        parsed = parse_github_file(buf.getvalue())
        self.assertEqual(parsed, {"default_target": ""})

    def test_delimiter_loops_on_collision(self):
        buf = io.StringIO()
        with mock.patch.object(
            get_env.secrets,
            "token_hex",
            side_effect=["deadbeef", "cafebabe"],
        ) as mock_hex:
            get_env.add_set_output_var("suffix", "prefix-deadbeef-end", buf)

        self.assertEqual(mock_hex.call_count, 2)
        mock_hex.assert_called_with(16)
        raw = buf.getvalue()
        self.assertIn("suffix<<cafebabe\n", raw)
        parsed = parse_github_file(raw)
        self.assertEqual(parsed, {"suffix": "prefix-deadbeef-end"})


class TestGetEnvDetailsAndOutputs(unittest.TestCase):
    def test_pull_request_multiline_branch_and_suffix(self):
        event = {
            "pull_request": {
                "number": 123,
                "title": "Fix $(id)",
                "head": {
                    "ref": "flpw-feat/my-branch\nevil=1",
                    "sha": "0123456789abcdef0123456789abcdef01234567",
                },
                "base": {
                    "repo": {
                        "commits_url": "https://api.github.com/repos/owner/repo/commits{/sha}",
                    }
                },
            }
        }
        commit_json = {
            "sha": "0123456789abcdef0123456789abcdef01234567",
            "commit": {"message": "test commit"},
        }
        args = argparse.Namespace(type="pull")
        with mock.patch.object(get_env, "get_commit_json", return_value=commit_json):
            data = get_env.get_details(event, args)

        self.assertEqual(data["commit_sha"], "01234567")
        self.assertEqual(data["branch_name"], "flpw-feat/my-branch\nevil=1")
        self.assertEqual(data["suffix"], "flpw-feat-my-branch\nevil=1-01234567")

        gh_env = io.StringIO()
        gh_out = io.StringIO()
        with mock.patch.dict(os.environ, {}, clear=False):
            os.environ.pop("DEFAULT_TARGET", None)
            get_env.add_envs(data, gh_env, gh_out, args)

        env_vars = parse_github_file(gh_env.getvalue())
        out_vars = parse_github_file(gh_out.getvalue())

        self.assertEqual(env_vars["BRANCH_NAME"], "flpw-feat/my-branch\nevil=1")
        self.assertEqual(env_vars["SUFFIX"], "flpw-feat-my-branch\nevil=1-01234567")
        self.assertEqual(env_vars["PULL_ID"], "123")
        self.assertEqual(
            set(out_vars.keys()),
            {
                "branch_name",
                "branch_name_urlencoded",
                "commit_sha",
                "default_target",
                "suffix",
            },
        )
        self.assertEqual(out_vars["branch_name"], "flpw-feat/my-branch\nevil=1")
        self.assertEqual(out_vars["suffix"], "flpw-feat-my-branch\nevil=1-01234567")
        self.assertEqual(out_vars["commit_sha"], "01234567")
        self.assertEqual(out_vars["default_target"], "")

    def test_tag_suffix_strips_refs_tags_and_replaces_slashes(self):
        event = {
            "ref": "refs/tags/flpw-1.2.3/rc1",
            "head_commit": {
                "id": "abcdef0123456789abcdef0123456789abcdef01",
                "message": "Release 1.2.3",
            },
        }
        args = argparse.Namespace(type="tag")
        data = get_env.get_details(event, args)

        self.assertEqual(data["branch_name"], "flpw-1.2.3/rc1")
        self.assertEqual(data["suffix"], "flpw-1.2.3-rc1")
        self.assertEqual(data["commit_sha"], "abcdef01")

    def test_other_push_suffix_generation(self):
        event = {
            "ref": "refs/heads/dev",
            "commits": [
                {
                    "id": "fedcba9876543210fedcba9876543210fedcba98",
                    "message": "dev push",
                }
            ],
        }
        args = argparse.Namespace(type="other")
        data = get_env.get_details(event, args)

        self.assertEqual(data["branch_name"], "dev")
        self.assertEqual(data["suffix"], "flpw-dev-fedcba98")


class TestGetCommitJsonTLS(unittest.TestCase):
    def test_urlopen_uses_default_tls_context(self):
        event = {
            "pull_request": {
                "head": {"sha": "abc123"},
                "base": {
                    "repo": {
                        "commits_url": "https://api.github.com/repos/owner/repo/commits{/sha}"
                    }
                },
            }
        }
        payload = json.dumps({"sha": "abc123", "commit": {"message": "hi"}}).encode(
            "utf-8"
        )
        fake_response = mock.MagicMock()
        fake_response.__enter__.return_value.read.return_value = payload

        with (
            mock.patch.dict(os.environ, {"GH_TOKEN": "tok_test"}, clear=False),
            mock.patch.object(
                get_env.urllib.request, "urlopen", return_value=fake_response
            ) as mock_urlopen,
        ):
            result = get_env.get_commit_json(event)

        self.assertEqual(result["sha"], "abc123")
        mock_urlopen.assert_called_once()
        call_args, call_kwargs = mock_urlopen.call_args
        self.assertEqual(len(call_args), 1)
        self.assertNotIn("context", call_kwargs)
        req = call_args[0]
        self.assertEqual(
            req.full_url, "https://api.github.com/repos/owner/repo/commits/abc123"
        )
        self.assertEqual(req.get_header("Authorization"), "Bearer tok_test")
        self.assertFalse(hasattr(get_env, "ssl"))

    def test_empty_or_missing_gh_token_omits_authorization_header(self):
        event = {
            "pull_request": {
                "head": {"sha": "abc123"},
                "base": {
                    "repo": {
                        "commits_url": "https://api.github.com/repos/owner/repo/commits{/sha}"
                    }
                },
            }
        }
        payload = json.dumps({"sha": "abc123", "commit": {"message": "hi"}}).encode(
            "utf-8"
        )
        fake_response = mock.MagicMock()
        fake_response.__enter__.return_value.read.return_value = payload

        for env_value in ("", None):
            with self.subTest(gh_token=env_value):
                with (
                    mock.patch.dict(os.environ, {}, clear=False),
                    mock.patch.object(
                        get_env.urllib.request, "urlopen", return_value=fake_response
                    ) as mock_urlopen,
                ):
                    if env_value is None:
                        os.environ.pop("GH_TOKEN", None)
                    else:
                        os.environ["GH_TOKEN"] = env_value
                    result = get_env.get_commit_json(event)

                self.assertEqual(result["sha"], "abc123")
                req = mock_urlopen.call_args[0][0]
                self.assertIsNone(req.get_header("Authorization"))

    def test_http_error_propagates(self):
        event = {
            "pull_request": {
                "head": {"sha": "abc123"},
                "base": {
                    "repo": {
                        "commits_url": "https://api.github.com/repos/owner/repo/commits{/sha}"
                    }
                },
            }
        }
        http_error = urllib.error.HTTPError(
            url="https://api.github.com/repos/owner/repo/commits/abc123",
            code=403,
            msg="rate limit exceeded",
            hdrs=None,
            fp=None,
        )

        with (
            mock.patch.dict(os.environ, {"GH_TOKEN": "tok_test"}, clear=False),
            mock.patch.object(
                get_env.urllib.request, "urlopen", side_effect=http_error
            ),
        ):
            with self.assertRaises(urllib.error.HTTPError) as ctx:
                get_env.get_commit_json(event)

        self.assertEqual(ctx.exception.code, 403)


class TestBuildWorkflowHardening(unittest.TestCase):
    def test_no_inline_untrusted_shell_expansions(self):
        workflow = (ROOT / ".github" / "workflows" / "build.yml").read_text(
            encoding="utf-8"
        )
        self.assertNotIn('elif [[ "${{ github.ref }}"', workflow)
        self.assertIn('elif [[ "$GITHUB_REF" == "refs/tags/"* ]]; then', workflow)
        self.assertIn(
            "FIRMWARE_API: ${{ steps.build-fw.outputs.firmware_api }}", workflow
        )
        self.assertNotIn(
            "API version: \\`${{ steps.build-fw.outputs.firmware_api }}\\`", workflow
        )
        self.assertIn("API version: \\`${FIRMWARE_API}\\`", workflow)

    def test_get_commit_details_passes_gh_token_and_fails_fast(self):
        workflow = (ROOT / ".github" / "workflows" / "build.yml").read_text(
            encoding="utf-8"
        )
        step_marker = '- name: "Get commit details"'
        self.assertIn(step_marker, workflow)
        step_start = workflow.index(step_marker)
        next_step = workflow.index("\n      - name:", step_start + len(step_marker))
        step_block = workflow[step_start:next_step]

        self.assertIn("GH_TOKEN: ${{ github.token }}", step_block)
        self.assertIn("set -euo pipefail", step_block)
        self.assertNotIn("|| cat", step_block)


if __name__ == "__main__":
    unittest.main()
