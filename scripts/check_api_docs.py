#!/usr/bin/env python3
"""Verify that Flipware compatibility docs match targets/f7/api_symbols.csv:L2.

Usage:
  python3 scripts/check_api_docs.py [--api-csv PATH] [DOC ...]
"""

import argparse
import re
import sys
from pathlib import Path

DEFAULT_API_CSV = Path("targets/f7/api_symbols.csv")
DEFAULT_DOCS = [
    Path("documentation/Install.md"),
    Path("website/public/faq/index.html"),
    Path("website/public/index.html"),
    Path("ReadMe.md"),
]

STALE_PATTERNS = [
    (
        re.compile(r"apps built for momentum keep working", re.IGNORECASE),
        "claims Momentum apps keep working unchanged",
    ),
    (
        re.compile(r"flipware uses the same app api", re.IGNORECASE),
        "claims Flipware uses the same app API as Momentum",
    ),
    (
        re.compile(r"flipware is on\s+\*{0,2}api\s+87\.", re.IGNORECASE),
        "cites API 87.x for current Flipware",
    ),
]


def read_api_version(csv_path: Path) -> str:
    """Return '<major>.<minor>' from line 2 of api_symbols.csv."""
    lines = csv_path.read_text(encoding="utf-8").splitlines()
    if len(lines) < 2:
        raise ValueError(f"{csv_path} has fewer than 2 lines")
    parts = [p.strip() for p in lines[1].split(",")]
    if (
        len(parts) < 3
        or parts[0] != "Version"
        or not re.fullmatch(r"\d+\.\d+", parts[2])
    ):
        raise ValueError(f"Unexpected API version line in {csv_path}:L2: {lines[1]!r}")
    return parts[2]


def check_docs(api_csv: Path, doc_paths: list[Path]) -> list[str]:
    """Return a list of error strings (empty when all docs match)."""
    version = read_api_version(api_csv)
    version_re = re.compile(rf"\bAPI\s+{re.escape(version)}\b")
    errors: list[str] = []

    for doc in doc_paths:
        if not doc.is_file():
            errors.append(f"{doc}: file not found")
            continue
        text = doc.read_text(encoding="utf-8")
        if not version_re.search(text):
            errors.append(
                f"{doc}: missing reference to 'API {version}' (declared in {api_csv}:L2)"
            )
        for pattern, reason in STALE_PATTERNS:
            if pattern.search(text):
                errors.append(f"{doc}: stale compatibility statement ({reason})")

    return errors


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--api-csv",
        type=Path,
        default=DEFAULT_API_CSV,
        help="Path to api_symbols.csv (default: targets/f7/api_symbols.csv)",
    )
    parser.add_argument(
        "docs",
        nargs="*",
        type=Path,
        help="Documentation files to verify (defaults to all 4 onboarding surfaces)",
    )
    args = parser.parse_args(argv)
    doc_paths = args.docs if args.docs else DEFAULT_DOCS

    try:
        version = read_api_version(args.api_csv)
    except (OSError, ValueError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1

    errors = check_docs(args.api_csv, doc_paths)
    if errors:
        for err in errors:
            print(f"::error::{err}", file=sys.stderr)
        return 1

    print(
        f"OK: compatibility docs match API {version} ({len(doc_paths)} files checked)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
