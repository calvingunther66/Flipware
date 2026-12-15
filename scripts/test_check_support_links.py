#!/usr/bin/env python3
"""Offline unit tests for scripts/check_support_links.py."""

import io
import json
import sys
import tempfile
import unittest
import urllib.error
import urllib.parse
from pathlib import Path
from unittest import mock

SCRIPTS_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPTS_DIR.parent
sys.path.insert(0, str(SCRIPTS_DIR))

import check_support_links as csl  # noqa: E402


class FakeResponse:
    def __init__(self, status: int, body: bytes = b""):
        self.status = status
        self._body = body

    def read(self) -> bytes:
        return self._body

    def getcode(self) -> int:
        return self.status

    def __enter__(self) -> "FakeResponse":
        return self

    def __exit__(self, exc_type, exc, tb) -> bool:
        return False


def make_http_error(url: str, code: int, msg: str = "error") -> urllib.error.HTTPError:
    return urllib.error.HTTPError(url, code, msg, hdrs=None, fp=io.BytesIO(b""))


class TestExtractDiscussionsLinks(unittest.TestCase):
    def test_scans_all_five_default_repo_files(self):
        docs = [REPO_ROOT / p for p in csl.DEFAULT_DOCS]
        endpoints, errors = csl.extract_discussions_links(docs)
        self.assertEqual(errors, [])
        self.assertIn(("calvingunther66", "flipware"), endpoints)
        url, referencing_docs = endpoints[("calvingunther66", "flipware")]
        self.assertEqual(url, "https://github.com/calvingunther66/Flipware/discussions")
        self.assertEqual(len(referencing_docs), 5)

    def test_reports_missing_file_and_missing_link(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            tmp = Path(tmpdir)
            missing = tmp / "does_not_exist.md"
            no_link = tmp / "plain.md"
            no_link.write_text("No discussions URL here.\n", encoding="utf-8")

            endpoints, errors = csl.extract_discussions_links([missing, no_link])
            self.assertEqual(endpoints, {})
            self.assertEqual(len(errors), 2)
            self.assertIn("file not found", errors[0])
            self.assertIn("missing GitHub Discussions support link", errors[1])


class TestVerifyDiscussionsEndpoint(unittest.TestCase):
    def test_api_http_200_has_discussions_true_passes(self):
        calls = []

        def fake_opener(req, timeout=None):
            calls.append(
                (req.get_method(), req.full_url, req.get_header("Authorization"))
            )
            return FakeResponse(200, json.dumps({"has_discussions": True}).encode())

        result = csl.verify_discussions_endpoint(
            "calvingunther66",
            "Flipware",
            "https://github.com/calvingunther66/Flipware/discussions",
            token="ghs_test_token",
            retry_delay=0.0,
            opener=fake_opener,
            sleeper=lambda _: None,
        )
        self.assertTrue(result.ok)
        self.assertIsNone(result.error)
        self.assertIsNone(result.warning)
        self.assertEqual(
            calls,
            [
                (
                    "GET",
                    "https://api.github.com/repos/calvingunther66/Flipware",
                    "Bearer ghs_test_token",
                )
            ],
        )

    def test_api_http_200_has_discussions_false_fails(self):
        def fake_opener(req, timeout=None):
            return FakeResponse(200, json.dumps({"has_discussions": False}).encode())

        result = csl.verify_discussions_endpoint(
            "calvingunther66",
            "Flipware",
            "https://github.com/calvingunther66/Flipware/discussions",
            retry_delay=0.0,
            opener=fake_opener,
            sleeper=lambda _: None,
        )
        self.assertFalse(result.ok)
        self.assertIn("has_discussions=false", result.error or "")

    def test_http_head_200_passes_when_api_restricted(self):
        calls = []

        def fake_opener(req, timeout=None):
            calls.append((req.get_method(), req.full_url))
            if urllib.parse.urlparse(req.full_url).hostname == "api.github.com":
                raise make_http_error(req.full_url, 403, "Forbidden")
            return FakeResponse(200)

        result = csl.verify_discussions_endpoint(
            "calvingunther66",
            "Flipware",
            "https://github.com/calvingunther66/Flipware/discussions",
            token="restricted_fork_token",
            retry_delay=0.0,
            opener=fake_opener,
            sleeper=lambda _: None,
        )
        self.assertTrue(result.ok)
        self.assertIsNone(result.error)
        self.assertEqual(
            calls,
            [
                ("GET", "https://api.github.com/repos/calvingunther66/Flipware"),
                ("HEAD", "https://github.com/calvingunther66/Flipware/discussions"),
            ],
        )

    def test_http_head_404_fails(self):
        def fake_opener(req, timeout=None):
            if urllib.parse.urlparse(req.full_url).hostname == "api.github.com":
                raise make_http_error(req.full_url, 403, "Forbidden")
            raise make_http_error(req.full_url, 404, "Not Found")

        result = csl.verify_discussions_endpoint(
            "calvingunther66",
            "Flipware",
            "https://github.com/calvingunther66/Flipware/discussions",
            retry_delay=0.0,
            opener=fake_opener,
            sleeper=lambda _: None,
        )
        self.assertFalse(result.ok)
        self.assertIn("HTTP 404", result.error or "")

    def test_transient_503_retries_and_succeeds_on_api(self):
        attempts = {"count": 0}
        sleeps = []

        def fake_opener(req, timeout=None):
            attempts["count"] += 1
            if attempts["count"] == 1:
                raise make_http_error(req.full_url, 503, "Service Unavailable")
            return FakeResponse(200, json.dumps({"has_discussions": True}).encode())

        result = csl.verify_discussions_endpoint(
            "calvingunther66",
            "Flipware",
            "https://github.com/calvingunther66/Flipware/discussions",
            retries=3,
            retry_delay=0.5,
            opener=fake_opener,
            sleeper=sleeps.append,
        )
        self.assertTrue(result.ok)
        self.assertEqual(attempts["count"], 2)
        self.assertEqual(sleeps, [0.5])

    def test_transient_503_retries_and_succeeds_on_head(self):
        attempts = {"count": 0}
        sleeps = []

        def fake_opener(req, timeout=None):
            attempts["count"] += 1
            if attempts["count"] == 1:
                raise make_http_error(req.full_url, 503, "Service Unavailable")
            return FakeResponse(200)

        result = csl.verify_discussions_endpoint(
            "calvingunther66",
            "Flipware",
            "https://github.com/calvingunther66/Flipware/discussions",
            skip_api=True,
            retries=3,
            retry_delay=0.25,
            opener=fake_opener,
            sleeper=sleeps.append,
        )
        self.assertTrue(result.ok)
        self.assertEqual(attempts["count"], 2)
        self.assertEqual(sleeps, [0.25])

    def test_persistent_503_warns_without_failing(self):
        def fake_opener(req, timeout=None):
            raise make_http_error(req.full_url, 503, "Service Unavailable")

        result = csl.verify_discussions_endpoint(
            "calvingunther66",
            "Flipware",
            "https://github.com/calvingunther66/Flipware/discussions",
            retries=2,
            retry_delay=0.0,
            opener=fake_opener,
            sleeper=lambda _: None,
        )
        self.assertTrue(result.ok)
        self.assertIsNone(result.error)
        self.assertIn("503", result.warning or "")

    def test_rate_limit_429_warns_without_failing(self):
        def fake_opener(req, timeout=None):
            raise make_http_error(req.full_url, 429, "Too Many Requests")

        result = csl.verify_discussions_endpoint(
            "calvingunther66",
            "Flipware",
            "https://github.com/calvingunther66/Flipware/discussions",
            retries=2,
            retry_delay=0.0,
            opener=fake_opener,
            sleeper=lambda _: None,
        )
        self.assertTrue(result.ok)
        self.assertIsNone(result.error)
        self.assertIn("429", result.warning or "")


class TestMainCLI(unittest.TestCase):
    def test_main_returns_zero_on_http_200(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            doc = Path(tmpdir) / "doc.md"
            doc.write_text(
                "Ask in https://github.com/calvingunther66/Flipware/discussions\n",
                encoding="utf-8",
            )
            fake_resp = FakeResponse(
                200, json.dumps({"has_discussions": True}).encode()
            )
            with mock.patch("urllib.request.urlopen", return_value=fake_resp):
                rc = csl.main(["--retry-delay", "0", str(doc)])
            self.assertEqual(rc, 0)

    def test_main_returns_nonzero_on_http_404(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            doc = Path(tmpdir) / "doc.md"
            doc.write_text(
                "Ask in https://github.com/calvingunther66/Flipware/discussions\n",
                encoding="utf-8",
            )
            err_404 = make_http_error(
                "https://github.com/calvingunther66/Flipware/discussions",
                404,
                "Not Found",
            )
            with mock.patch("urllib.request.urlopen", side_effect=err_404):
                rc = csl.main(["--skip-api", "--retry-delay", "0", str(doc)])
            self.assertEqual(rc, 1)


if __name__ == "__main__":
    unittest.main()
