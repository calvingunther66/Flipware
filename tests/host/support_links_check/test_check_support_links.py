#!/usr/bin/env python3
"""Offline unit tests for scripts/check_support_links.py."""

import importlib.util
import io
import json
import sys
import tempfile
import unittest
import urllib.error
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[3]
SPEC = importlib.util.spec_from_file_location(
    "check_support_links", ROOT / "scripts" / "check_support_links.py"
)
check_support_links = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = check_support_links
SPEC.loader.exec_module(check_support_links)


class _FakeResponse:
    def __init__(self, status: int, body: bytes = b""):
        self.status = status
        self._body = body

    def getcode(self) -> int:
        return self.status

    def read(self) -> bytes:
        return self._body

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc, tb):
        return False


def _http_error(url: str, code: int, body: bytes = b"") -> urllib.error.HTTPError:
    return urllib.error.HTTPError(
        url=url,
        code=code,
        msg=f"HTTP {code}",
        hdrs=None,
        fp=io.BytesIO(body),
    )


class TestCheckSupportLinks(unittest.TestCase):
    def test_scans_repo_default_docs_offline(self):
        docs = [ROOT / p for p in check_support_links.DEFAULT_DOCS]
        payload = json.dumps(
            {
                "has_discussions": False,
                "has_issues": True,
                "has_wiki": True,
            }
        ).encode("utf-8")

        def fake_opener(req, timeout=None):
            self.assertEqual(
                req.full_url,
                "https://api.github.com/repos/calvingunther66/Flipware",
            )
            return _FakeResponse(200, payload)

        result = check_support_links.check_support_links(
            docs, opener=fake_opener, sleep_fn=lambda _: None
        )
        self.assertEqual(result.errors, [])
        self.assertEqual(result.warnings, [])
        self.assertGreater(len(result.checked_urls), 0)

    def test_discussions_enabled_via_api_passes(self):
        with tempfile.TemporaryDirectory() as tmp:
            doc = Path(tmp) / "ReadMe.md"
            doc.write_text(
                "Ask in [Discussions](https://github.com/calvingunther66/Flipware/discussions).\n",
                encoding="utf-8",
            )
            payload = json.dumps({"has_discussions": True}).encode("utf-8")

            def fake_opener(req, timeout=None):
                self.assertEqual(req.get_method(), "GET")
                self.assertEqual(req.headers.get("Authorization"), "Bearer test-token")
                return _FakeResponse(200, payload)

            result = check_support_links.check_support_links(
                [doc],
                token="test-token",
                opener=fake_opener,
                sleep_fn=lambda _: None,
            )
            self.assertEqual(result.errors, [])
            self.assertEqual(result.warnings, [])
            self.assertEqual(
                result.checked_urls,
                ["https://github.com/calvingunther66/Flipware/discussions"],
            )

    def test_discussions_disabled_via_api_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            doc = Path(tmp) / "config.yml"
            doc.write_text(
                "url: https://github.com/calvingunther66/Flipware/discussions\n",
                encoding="utf-8",
            )
            payload = json.dumps({"has_discussions": False}).encode("utf-8")

            result = check_support_links.check_support_links(
                [doc],
                opener=lambda req, timeout=None: _FakeResponse(200, payload),
                sleep_fn=lambda _: None,
            )
            self.assertEqual(len(result.errors), 1)
            self.assertIn("has_discussions=false", result.errors[0])

    def test_api_403_falls_back_to_head_200(self):
        with tempfile.TemporaryDirectory() as tmp:
            doc = Path(tmp) / "Install.md"
            doc.write_text(
                "See https://github.com/calvingunther66/Flipware/discussions\n",
                encoding="utf-8",
            )
            calls: list[tuple[str, str]] = []

            def fake_opener(req, timeout=None):
                calls.append((req.get_method(), req.full_url))
                if req.full_url.startswith("https://api.github.com/"):
                    raise _http_error(req.full_url, 403)
                return _FakeResponse(200)

            result = check_support_links.check_support_links(
                [doc], opener=fake_opener, sleep_fn=lambda _: None
            )
            self.assertEqual(result.errors, [])
            self.assertEqual(len(result.warnings), 1)
            self.assertIn("HTTP 403", result.warnings[0])
            self.assertEqual(
                calls,
                [
                    ("GET", "https://api.github.com/repos/calvingunther66/Flipware"),
                    ("HEAD", "https://github.com/calvingunther66/Flipware/discussions"),
                ],
            )

    def test_api_403_falls_back_to_head_404_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            doc = Path(tmp) / "faq.html"
            doc.write_text(
                '<a href="https://github.com/calvingunther66/Flipware/discussions">Help</a>\n',
                encoding="utf-8",
            )

            def fake_opener(req, timeout=None):
                if req.full_url.startswith("https://api.github.com/"):
                    raise _http_error(req.full_url, 403)
                raise _http_error(req.full_url, 404)

            result = check_support_links.check_support_links(
                [doc], opener=fake_opener, sleep_fn=lambda _: None
            )
            self.assertEqual(len(result.errors), 1)
            self.assertIn("HTTP 404", result.errors[0])

    def test_transient_503_retries_and_succeeds(self):
        with tempfile.TemporaryDirectory() as tmp:
            doc = Path(tmp) / "docs.html"
            doc.write_text(
                '<a href="https://github.com/calvingunther66/Flipware/discussions">Discussions</a>\n',
                encoding="utf-8",
            )
            head_attempts = 0
            sleeps: list[float] = []

            def fake_opener(req, timeout=None):
                nonlocal head_attempts
                if req.full_url.startswith("https://api.github.com/"):
                    raise _http_error(req.full_url, 429)
                head_attempts += 1
                if head_attempts < 3:
                    raise _http_error(req.full_url, 503)
                return _FakeResponse(200)

            result = check_support_links.check_support_links(
                [doc],
                retries=3,
                retry_delay=0.5,
                opener=fake_opener,
                sleep_fn=sleeps.append,
            )
            self.assertEqual(result.errors, [])
            self.assertEqual(head_attempts, 3)
            self.assertEqual(sleeps, [0.5, 1.0])

    def test_persistent_503_and_429_warn_without_failing(self):
        with tempfile.TemporaryDirectory() as tmp:
            doc = Path(tmp) / "docs.html"
            doc.write_text(
                "https://github.com/calvingunther66/Flipware/discussions\n",
                encoding="utf-8",
            )

            for status_code in (503, 429):
                with self.subTest(status_code=status_code):

                    def fake_opener(req, timeout=None, code=status_code):
                        raise _http_error(req.full_url, code)

                    result = check_support_links.check_support_links(
                        [doc],
                        retries=2,
                        retry_delay=0.1,
                        opener=fake_opener,
                        sleep_fn=lambda _: None,
                    )
                    self.assertEqual(result.errors, [])
                    self.assertTrue(
                        any(f"HTTP {status_code}" in w for w in result.warnings),
                        result.warnings,
                    )

    def test_main_returns_nonzero_on_404_and_zero_on_200(self):
        with tempfile.TemporaryDirectory() as tmp:
            doc = Path(tmp) / "ReadMe.md"
            doc.write_text(
                "https://github.com/calvingunther66/Flipware/discussions\n",
                encoding="utf-8",
            )

            def opener_404(req, timeout=None):
                if req.full_url.startswith("https://api.github.com/"):
                    raise _http_error(req.full_url, 403)
                raise _http_error(req.full_url, 404)

            with (
                mock.patch.object(
                    check_support_links.urllib.request,
                    "urlopen",
                    side_effect=opener_404,
                ),
                mock.patch.object(check_support_links.time, "sleep"),
            ):
                exit_code = check_support_links.main(["--retries", "1", str(doc)])
                self.assertEqual(exit_code, 1)

            payload = json.dumps({"has_discussions": True}).encode("utf-8")
            with mock.patch.object(
                check_support_links.urllib.request,
                "urlopen",
                return_value=_FakeResponse(200, payload),
            ):
                exit_code = check_support_links.main([str(doc)])
                self.assertEqual(exit_code, 0)

    def test_missing_doc_file_fails(self):
        missing = Path("/nonexistent/path/to/missing_doc.md")
        result = check_support_links.check_support_links(
            [missing],
            opener=lambda req, timeout=None: _FakeResponse(200, b"{}"),
            sleep_fn=lambda _: None,
        )
        self.assertEqual(len(result.errors), 1)
        self.assertIn("file not found", result.errors[0])


if __name__ == "__main__":
    unittest.main()
