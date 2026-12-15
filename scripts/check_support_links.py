#!/usr/bin/env python3
"""Verify that Flipware support links point to active GitHub Discussions endpoints.

Usage:
  python3 scripts/check_support_links.py [--token TOKEN] [DOC ...]
"""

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
from typing import Callable

DEFAULT_DOCS = [
    Path(".github/ISSUE_TEMPLATE/config.yml"),
    Path("website/public/docs/index.html"),
    Path("website/public/faq/index.html"),
    Path("ReadMe.md"),
    Path("documentation/Install.md"),
]

DISCUSSIONS_URL_RE = re.compile(
    r"https://github\.com/([A-Za-z0-9_.-]+)/([A-Za-z0-9_.-]+)/discussions(?:/[^\s\"'<>)\]]*)?",
    re.IGNORECASE,
)

USER_AGENT = "flipware-support-link-checker"
DEFAULT_TIMEOUT = 15.0
DEFAULT_RETRIES = 3
DEFAULT_RETRY_DELAY = 1.0


@dataclass(frozen=True)
class CheckResult:
    url: str
    ok: bool
    warning: str | None = None
    error: str | None = None


def extract_discussions_links(
    doc_paths: list[Path],
) -> tuple[dict[tuple[str, str], tuple[str, list[Path]]], list[str]]:
    """Scan docs for GitHub Discussions URLs.

    Returns:
      - mapping of (owner_lower, repo_lower) -> (canonical_url, [referencing_docs])
      - list of file-level error strings (missing files or files without links)
    """
    endpoints: dict[tuple[str, str], tuple[str, list[Path]]] = {}
    errors: list[str] = []

    for doc in doc_paths:
        if not doc.is_file():
            errors.append(f"{doc}: file not found")
            continue
        text = doc.read_text(encoding="utf-8")
        matches = list(DISCUSSIONS_URL_RE.finditer(text))
        if not matches:
            errors.append(f"{doc}: missing GitHub Discussions support link")
            continue
        for match in matches:
            owner, repo = match.group(1), match.group(2)
            key = (owner.lower(), repo.lower())
            canonical_url = f"https://github.com/{owner}/{repo}/discussions"
            if key not in endpoints:
                endpoints[key] = (canonical_url, [doc])
            elif doc not in endpoints[key][1]:
                endpoints[key][1].append(doc)

    return endpoints, errors


def _request_with_retry(
    req_factory: Callable[[], urllib.request.Request],
    *,
    timeout: float,
    retries: int,
    retry_delay: float,
    opener: Callable[..., object] | None = None,
    sleeper: Callable[[float], None] | None = None,
) -> tuple[int | None, bytes, str | None]:
    """Perform an HTTP request with retry on transient 5xx errors.

    Returns (status_code, body_bytes, transport_error_message).
    """
    open_url = opener if opener is not None else urllib.request.urlopen
    sleep_fn = sleeper if sleeper is not None else time.sleep
    attempts = max(1, retries)
    last_status: int | None = None
    last_err: str | None = None

    for attempt in range(attempts):
        try:
            with open_url(req_factory(), timeout=timeout) as resp:
                status = getattr(resp, "status", None)
                if status is None:
                    status = resp.getcode()
                body = resp.read()
                if 500 <= status < 600:
                    last_status = status
                    if attempt + 1 < attempts:
                        sleep_fn(retry_delay * (2**attempt))
                        continue
                    return status, body, None
                return status, body, None
        except urllib.error.HTTPError as exc:
            status = exc.code
            if 500 <= status < 600:
                last_status = status
                if attempt + 1 < attempts:
                    sleep_fn(retry_delay * (2**attempt))
                    continue
            return status, b"", None
        except urllib.error.URLError as exc:
            last_err = str(exc.reason)
            if attempt + 1 < attempts:
                sleep_fn(retry_delay * (2**attempt))
                continue
            return last_status, b"", last_err

    return last_status, b"", last_err


def _check_via_github_api(
    owner: str,
    repo: str,
    *,
    token: str | None,
    timeout: float,
    retries: int,
    retry_delay: float,
    opener: Callable[..., object] | None = None,
    sleeper: Callable[[float], None] | None = None,
) -> tuple[bool | None, str | None]:
    """Query the GitHub repo API for ``has_discussions``.

    Returns (has_discussions_or_none_to_fallback, reason_for_fallback).
    """
    api_url = f"https://api.github.com/repos/{owner}/{repo}"
    headers = {
        "Accept": "application/vnd.github+json",
        "User-Agent": USER_AGENT,
    }
    if token:
        headers["Authorization"] = f"Bearer {token}"

    status, body, transport_err = _request_with_retry(
        lambda: urllib.request.Request(api_url, headers=headers, method="GET"),
        timeout=timeout,
        retries=retries,
        retry_delay=retry_delay,
        opener=opener,
        sleeper=sleeper,
    )

    if transport_err is not None:
        return None, f"GitHub API request failed ({transport_err})"

    if status == 200:
        try:
            payload = json.loads(body.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError) as exc:
            return None, f"GitHub API returned invalid JSON ({exc})"
        if isinstance(payload, dict) and isinstance(
            payload.get("has_discussions"), bool
        ):
            return payload["has_discussions"], None
        return None, "GitHub API response missing boolean 'has_discussions'"

    return None, f"GitHub API returned HTTP {status}"


def _check_via_http_head(
    url: str,
    *,
    timeout: float,
    retries: int,
    retry_delay: float,
    opener: Callable[..., object] | None = None,
    sleeper: Callable[[float], None] | None = None,
) -> CheckResult:
    """Verify a support URL via HTTP HEAD with retry on 5xx responses."""
    headers = {"User-Agent": USER_AGENT}
    status, _body, transport_err = _request_with_retry(
        lambda: urllib.request.Request(url, headers=headers, method="HEAD"),
        timeout=timeout,
        retries=retries,
        retry_delay=retry_delay,
        opener=opener,
        sleeper=sleeper,
    )

    if transport_err is not None:
        return CheckResult(
            url=url,
            ok=True,
            warning=f"{url}: could not verify due to network error ({transport_err})",
        )

    if status is not None and 200 <= status < 400:
        return CheckResult(url=url, ok=True)

    if status in (404, 410):
        return CheckResult(
            url=url,
            ok=False,
            error=(
                f"{url}: returned HTTP {status} "
                "(GitHub Discussions appears to be disabled)"
            ),
        )

    if status == 429 or (status is not None and 500 <= status < 600):
        return CheckResult(
            url=url,
            ok=True,
            warning=f"{url}: skipped hard failure after HTTP {status}",
        )

    return CheckResult(
        url=url,
        ok=True,
        warning=f"{url}: unexpected HTTP {status} during HEAD check",
    )


def verify_discussions_endpoint(
    owner: str,
    repo: str,
    url: str,
    *,
    token: str | None = None,
    skip_api: bool = False,
    timeout: float = DEFAULT_TIMEOUT,
    retries: int = DEFAULT_RETRIES,
    retry_delay: float = DEFAULT_RETRY_DELAY,
    opener: Callable[..., object] | None = None,
    sleeper: Callable[[float], None] | None = None,
) -> CheckResult:
    """Verify that GitHub Discussions is enabled for ``owner/repo``."""
    if not skip_api:
        has_discussions, fallback_reason = _check_via_github_api(
            owner,
            repo,
            token=token,
            timeout=timeout,
            retries=retries,
            retry_delay=retry_delay,
            opener=opener,
            sleeper=sleeper,
        )
        if has_discussions is True:
            return CheckResult(url=url, ok=True)
        if has_discussions is False:
            return CheckResult(
                url=url,
                ok=False,
                error=(
                    f"{url}: GitHub Discussions is disabled in repository settings "
                    f"(has_discussions=false for {owner}/{repo})"
                ),
            )
        head_result = _check_via_http_head(
            url,
            timeout=timeout,
            retries=retries,
            retry_delay=retry_delay,
            opener=opener,
            sleeper=sleeper,
        )
        if head_result.warning and fallback_reason:
            return CheckResult(
                url=url,
                ok=head_result.ok,
                warning=f"{fallback_reason}; fallback HEAD check: {head_result.warning}",
                error=head_result.error,
            )
        return head_result

    return _check_via_http_head(
        url,
        timeout=timeout,
        retries=retries,
        retry_delay=retry_delay,
        opener=opener,
        sleeper=sleeper,
    )


def check_support_links(
    doc_paths: list[Path],
    *,
    token: str | None = None,
    skip_api: bool = False,
    timeout: float = DEFAULT_TIMEOUT,
    retries: int = DEFAULT_RETRIES,
    retry_delay: float = DEFAULT_RETRY_DELAY,
    opener: Callable[..., object] | None = None,
    sleeper: Callable[[float], None] | None = None,
) -> tuple[list[str], list[str], int]:
    """Check all support links across ``doc_paths``.

    Returns (errors, warnings, checked_endpoint_count).
    """
    endpoints, errors = extract_discussions_links(doc_paths)
    warnings: list[str] = []

    for (_owner_l, _repo_l), (canonical_url, docs) in endpoints.items():
        match = DISCUSSIONS_URL_RE.fullmatch(canonical_url)
        assert match is not None
        owner, repo = match.group(1), match.group(2)
        result = verify_discussions_endpoint(
            owner,
            repo,
            canonical_url,
            token=token,
            skip_api=skip_api,
            timeout=timeout,
            retries=retries,
            retry_delay=retry_delay,
            opener=opener,
            sleeper=sleeper,
        )
        doc_list = ", ".join(str(d) for d in docs)
        if not result.ok and result.error:
            errors.append(f"{result.error} (referenced in {doc_list})")
        if result.warning:
            warnings.append(f"{result.warning} (referenced in {doc_list})")

    return errors, warnings, len(endpoints)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--token",
        default=os.environ.get("GITHUB_TOKEN", ""),
        help="GitHub API token (defaults to GITHUB_TOKEN environment variable)",
    )
    parser.add_argument(
        "--skip-api",
        action="store_true",
        help="Skip the GitHub API check and use HTTP HEAD directly",
    )
    parser.add_argument(
        "--timeout",
        type=float,
        default=DEFAULT_TIMEOUT,
        help=f"HTTP request timeout in seconds (default: {DEFAULT_TIMEOUT})",
    )
    parser.add_argument(
        "--retries",
        type=int,
        default=DEFAULT_RETRIES,
        help=f"Max attempts for transient 5xx errors (default: {DEFAULT_RETRIES})",
    )
    parser.add_argument(
        "--retry-delay",
        type=float,
        default=DEFAULT_RETRY_DELAY,
        help=f"Base backoff delay in seconds between retries (default: {DEFAULT_RETRY_DELAY})",
    )
    parser.add_argument(
        "docs",
        nargs="*",
        type=Path,
        help="Files to scan for GitHub Discussions support links",
    )
    args = parser.parse_args(argv)
    doc_paths = args.docs if args.docs else DEFAULT_DOCS

    errors, warnings, endpoint_count = check_support_links(
        doc_paths,
        token=args.token or None,
        skip_api=args.skip_api,
        timeout=args.timeout,
        retries=args.retries,
        retry_delay=args.retry_delay,
    )

    for warn in warnings:
        print(f"::warning::{warn}", file=sys.stderr)

    if errors:
        for err in errors:
            print(f"::error::{err}", file=sys.stderr)
        return 1

    print(
        f"OK: support links verified ({endpoint_count} endpoint(s) across {len(doc_paths)} files)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
