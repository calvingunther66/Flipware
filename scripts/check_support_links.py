#!/usr/bin/env python3
"""Verify that GitHub repository support links in Flipware docs are active.

Scans user-facing support documentation for links to Flipware GitHub support
endpoints (such as Discussions, Issues, and Wiki) and checks that each target
is enabled via the GitHub Repos API (falling back to an HTTP HEAD check with
retries on transient 5xx errors).

Usage:
  python3 scripts/check_support_links.py [--repo OWNER/REPO] [DOC ...]
"""

from __future__ import annotations

import argparse
import json
import os
import re
import sys
import time
import urllib.error
import urllib.request
from dataclasses import dataclass
from pathlib import Path
from collections.abc import Callable

DEFAULT_REPO = "calvingunther66/Flipware"
DEFAULT_DOCS = [
    Path(".github/ISSUE_TEMPLATE/config.yml"),
    Path("website/public/docs/index.html"),
    Path("website/public/faq/index.html"),
    Path("ReadMe.md"),
    Path("documentation/Install.md"),
]

USER_AGENT = "flipware-check-support-links"
DEFAULT_TIMEOUT = 15.0
DEFAULT_RETRIES = 3
DEFAULT_RETRY_DELAY = 1.0

# Maps GitHub repository support path segments to the boolean feature field
# returned by GET /repos/{owner}/{repo}.
FEATURE_FIELDS: dict[str, str] = {
    "discussions": "has_discussions",
    "issues": "has_issues",
    "wiki": "has_wiki",
}

TRAILING_PUNCTUATION = ".,;:"


@dataclass(frozen=True)
class SupportLink:
    """A support endpoint URL discovered in a documentation file."""

    doc: Path
    url: str
    endpoint: str


@dataclass(frozen=True)
class CheckResult:
    """Outcome of checking all support links across documentation files."""

    checked_urls: list[str]
    errors: list[str]
    warnings: list[str]


def build_support_url_pattern(repo: str) -> re.Pattern[str]:
    """Build a case-insensitive regex matching repo support endpoint URLs."""
    endpoints = "|".join(re.escape(k) for k in FEATURE_FIELDS)
    return re.compile(
        rf"https://github\.com/{re.escape(repo)}/({endpoints})(?:/[^\s\"'<>)\]]*)?",
        re.IGNORECASE,
    )


def extract_support_links(
    doc_paths: list[Path], repo: str = DEFAULT_REPO
) -> tuple[list[SupportLink], list[str]]:
    """Scan doc_paths for GitHub repository support links.

    Returns (links, file_errors).
    """
    pattern = build_support_url_pattern(repo)
    links: list[SupportLink] = []
    errors: list[str] = []

    for doc in doc_paths:
        if not doc.is_file():
            errors.append(f"{doc}: file not found")
            continue
        text = doc.read_text(encoding="utf-8")
        for match in pattern.finditer(text):
            raw_url = match.group(0).rstrip(TRAILING_PUNCTUATION)
            endpoint = match.group(1).lower()
            links.append(SupportLink(doc=doc, url=raw_url, endpoint=endpoint))

    return links, errors


def _request_with_retry(
    url: str,
    *,
    method: str,
    headers: dict[str, str],
    timeout: float,
    retries: int,
    retry_delay: float,
    opener: Callable[..., object],
    sleep_fn: Callable[[float], None],
) -> tuple[int, bytes]:
    """Execute an HTTP request, retrying transient 5xx responses."""
    attempts = max(1, retries)
    last_status: int | None = None
    last_body = b""

    for attempt in range(attempts):
        req = urllib.request.Request(url, headers=headers, method=method)
        try:
            with opener(req, timeout=timeout) as resp:
                status = getattr(resp, "status", None)
                if status is None:
                    status = resp.getcode()
                body = resp.read() if method != "HEAD" else b""
                if 500 <= status < 600 and attempt + 1 < attempts:
                    last_status = status
                    last_body = body
                    sleep_fn(retry_delay * (2**attempt))
                    continue
                return status, body
        except urllib.error.HTTPError as exc:
            status = exc.code
            body = b""
            try:
                body = exc.read()
            except Exception:
                pass
            if 500 <= status < 600 and attempt + 1 < attempts:
                last_status = status
                last_body = body
                sleep_fn(retry_delay * (2**attempt))
                continue
            return status, body

    assert last_status is not None
    return last_status, last_body


def fetch_repo_metadata(
    repo: str,
    *,
    token: str | None = None,
    timeout: float = DEFAULT_TIMEOUT,
    retries: int = DEFAULT_RETRIES,
    retry_delay: float = DEFAULT_RETRY_DELAY,
    opener: Callable[..., object] | None = None,
    sleep_fn: Callable[[float], None] | None = None,
) -> tuple[dict[str, object] | None, str | None]:
    """Query the GitHub Repos API for feature flags.

    Returns (metadata_dict, warning_message). When the API is unavailable due to
    rate limits, restricted tokens, or server/network errors, returns
    (None, reason) so callers can fall back to an HTTP HEAD check.
    """
    opener = opener or urllib.request.urlopen
    sleep_fn = sleep_fn or time.sleep
    api_url = f"https://api.github.com/repos/{repo}"
    headers = {
        "Accept": "application/vnd.github+json",
        "User-Agent": USER_AGENT,
    }
    if token:
        headers["Authorization"] = f"Bearer {token}"

    try:
        status, body = _request_with_retry(
            api_url,
            method="GET",
            headers=headers,
            timeout=timeout,
            retries=retries,
            retry_delay=retry_delay,
            opener=opener,
            sleep_fn=sleep_fn,
        )
    except (urllib.error.URLError, TimeoutError, OSError) as exc:
        return None, f"GitHub API request failed ({exc}); falling back to HTTP HEAD"

    if status == 200:
        try:
            data = json.loads(body.decode("utf-8"))
            if isinstance(data, dict):
                return data, None
        except (UnicodeDecodeError, json.JSONDecodeError) as exc:
            return (
                None,
                f"GitHub API returned invalid JSON ({exc}); falling back to HTTP HEAD",
            )
        return None, "GitHub API returned unexpected payload; falling back to HTTP HEAD"

    return (
        None,
        f"GitHub API returned HTTP {status} for {api_url}; falling back to HTTP HEAD",
    )


def check_url_http(
    url: str,
    *,
    timeout: float = DEFAULT_TIMEOUT,
    retries: int = DEFAULT_RETRIES,
    retry_delay: float = DEFAULT_RETRY_DELAY,
    opener: Callable[..., object] | None = None,
    sleep_fn: Callable[[float], None] | None = None,
) -> tuple[str, str]:
    """Verify a support URL via HTTP HEAD (with GET fallback on 405).

    Returns (outcome, detail) where outcome is one of 'ok', 'error', 'warn'.
    """
    opener = opener or urllib.request.urlopen
    sleep_fn = sleep_fn or time.sleep
    headers = {"User-Agent": USER_AGENT}
    try:
        status, _ = _request_with_retry(
            url,
            method="HEAD",
            headers=headers,
            timeout=timeout,
            retries=retries,
            retry_delay=retry_delay,
            opener=opener,
            sleep_fn=sleep_fn,
        )
        if status == 405:
            status, _ = _request_with_retry(
                url,
                method="GET",
                headers=headers,
                timeout=timeout,
                retries=retries,
                retry_delay=retry_delay,
                opener=opener,
                sleep_fn=sleep_fn,
            )
    except (urllib.error.URLError, TimeoutError, OSError) as exc:
        return "warn", f"could not reach {url} ({exc})"

    if 200 <= status < 400:
        return "ok", f"HTTP {status}"
    if status in (404, 410):
        return "error", f"HTTP {status} (endpoint disabled or missing)"
    if status == 429 or 500 <= status < 600:
        return "warn", f"HTTP {status} (rate limited or transient server error)"
    return "warn", f"unexpected HTTP {status}"


def check_support_links(
    doc_paths: list[Path],
    *,
    repo: str = DEFAULT_REPO,
    token: str | None = None,
    timeout: float = DEFAULT_TIMEOUT,
    retries: int = DEFAULT_RETRIES,
    retry_delay: float = DEFAULT_RETRY_DELAY,
    opener: Callable[..., object] | None = None,
    sleep_fn: Callable[[float], None] | None = None,
) -> CheckResult:
    """Scan doc_paths and validate every discovered Flipware support link."""
    links, errors = extract_support_links(doc_paths, repo=repo)
    warnings: list[str] = []

    if not links:
        return CheckResult(checked_urls=[], errors=errors, warnings=warnings)

    # Group occurrences by unique URL (preserving first-seen order).
    by_url: dict[str, list[SupportLink]] = {}
    for link in links:
        by_url.setdefault(link.url, []).append(link)

    repo_meta, api_warning = fetch_repo_metadata(
        repo,
        token=token,
        timeout=timeout,
        retries=retries,
        retry_delay=retry_delay,
        opener=opener,
        sleep_fn=sleep_fn,
    )
    if api_warning:
        warnings.append(api_warning)

    checked_urls: list[str] = []
    for url, occurrences in by_url.items():
        checked_urls.append(url)
        endpoint = occurrences[0].endpoint
        feature_field = FEATURE_FIELDS.get(endpoint)
        doc_list = ", ".join(sorted({str(o.doc) for o in occurrences}))

        feature_enabled: object = (
            repo_meta.get(feature_field)
            if (repo_meta is not None and feature_field)
            else None
        )

        if isinstance(feature_enabled, bool):
            if not feature_enabled:
                errors.append(
                    f"{doc_list}: {url} is disabled on {repo} ({feature_field}=false)"
                )
            continue

        outcome, detail = check_url_http(
            url,
            timeout=timeout,
            retries=retries,
            retry_delay=retry_delay,
            opener=opener,
            sleep_fn=sleep_fn,
        )
        if outcome == "error":
            errors.append(f"{doc_list}: {url} returned {detail}")
        elif outcome == "warn":
            warnings.append(f"{doc_list}: {url} skipped ({detail})")

    return CheckResult(
        checked_urls=checked_urls,
        errors=errors,
        warnings=warnings,
    )


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--repo",
        default=DEFAULT_REPO,
        help=f"GitHub repository in OWNER/REPO format (default: {DEFAULT_REPO})",
    )
    parser.add_argument(
        "--retries",
        type=int,
        default=DEFAULT_RETRIES,
        help=f"Max attempts for transient 5xx responses (default: {DEFAULT_RETRIES})",
    )
    parser.add_argument(
        "--retry-delay",
        type=float,
        default=DEFAULT_RETRY_DELAY,
        help=f"Initial retry backoff in seconds (default: {DEFAULT_RETRY_DELAY})",
    )
    parser.add_argument(
        "--timeout",
        type=float,
        default=DEFAULT_TIMEOUT,
        help=f"HTTP timeout in seconds (default: {DEFAULT_TIMEOUT})",
    )
    parser.add_argument(
        "docs",
        nargs="*",
        type=Path,
        help="Documentation files to scan (defaults to the 5 support surfaces)",
    )
    args = parser.parse_args(argv)
    doc_paths = args.docs if args.docs else DEFAULT_DOCS
    token = os.environ.get("GITHUB_TOKEN") or None

    result = check_support_links(
        doc_paths,
        repo=args.repo,
        token=token,
        timeout=args.timeout,
        retries=args.retries,
        retry_delay=args.retry_delay,
    )

    for warning in result.warnings:
        print(f"::warning::{warning}", file=sys.stderr)

    if result.errors:
        for err in result.errors:
            print(f"::error::{err}", file=sys.stderr)
        return 1

    print(
        f"OK: verified {len(result.checked_urls)} support link(s) across "
        f"{len(doc_paths)} file(s)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
