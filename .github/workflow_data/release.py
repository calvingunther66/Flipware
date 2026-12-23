#!/usr/bin/env python3
"""Helpers for .github/workflows/release.yml.

  release.py notes --tag TAG --changelog CHANGELOG.md --template release.md --out notes.md [--include-vgm]
  release.py sums  --out SHA256SUMS FILE [FILE ...]
  release.py check-tag TAG        (exit 1 if TAG is not a release tag)
  release.py is-prerelease TAG    (prints "true" or "false")
  release.py vgm-tag --file FILE  (prints the pinned VGM release tag, or "none")
  release.py vgm-sha256 --file FILE (prints the pinned VGM .uf2 SHA-256 digest)
  release.py verify-sha256 --expected HASH FILE (exit 1 on mismatch)
  release.py verify-catalog --dir DIR [--tag TAG]  (verify catalog.json and .fap digests)

Release tags look like `flpw-001`; release candidates add `-rcN`, for example
`flpw-001-rc1`, and are published as pre-releases. The rolling `flpw-dev` tag
is also published as a pre-release from `dev` pushes using `## Unreleased`.
"""

import argparse
import hashlib
import hmac
import json
import os
import re
import sys

DEV_TAG = "flpw-dev"
VGM_UNCONFIGURED_SENTINEL = "none"
ZERO_SHA256 = "0" * 64
TAG_RE = re.compile(r"flpw-(?P<number>[0-9]+)(?P<rc>-rc[0-9]+)?")
VGM_TAG_RE = re.compile(r"^[A-Za-z0-9._-]+$")
FAP_NAME_RE = re.compile(r"^[A-Za-z0-9._-]+\.fap$")
SHA256_RE = re.compile(r"^[0-9a-fA-F]{64}$")
MD5_RE = re.compile(r"^[0-9a-f]{32}$")


def parse_tag(tag):
    """Return (base_tag, is_prerelease) for a release tag, or None if it isn't one."""
    if tag == DEV_TAG:
        return DEV_TAG, True
    match = TAG_RE.fullmatch(tag)
    if match is None:
        return None
    return "flpw-" + match.group("number"), match.group("rc") is not None


def is_prerelease(tag):
    parsed = parse_tag(tag)
    return parsed is not None and parsed[1]


def extract_section(changelog, tag):
    """Return the body of the CHANGELOG.md section for `tag`.

    A section starts at a level-2 heading whose first word is the tag, for
    example `## flpw-001 - 2027-01-15`, and runs to the next level-2 heading.
    Returns None when there is no such section or it is empty.
    """
    heading = re.compile(r"^##[ \t]+\[?" + re.escape(tag) + r"\]?(?=[ \t]|$)", re.M)
    start = heading.search(changelog)
    if start is None:
        return None
    body_start = changelog.find("\n", start.end())
    if body_start == -1:
        return None
    next_heading = re.compile(r"^##[ \t]", re.M).search(changelog, body_start)
    body = changelog[body_start : next_heading.start() if next_heading else None]
    body = body.strip()
    return body or None


def release_notes_body(changelog, tag):
    """Pick the changelog text for `tag`, or return None.

    A final release (`flpw-001`) needs its own section: the maintainer renames
    `## Unreleased` before tagging. A release candidate is cut earlier, so it
    uses its own section if there is one, then the final tag's section, then
    `## Unreleased`. The rolling `flpw-dev` pre-release always uses
    `## Unreleased` (falling back to a short notice if empty).
    """
    if tag == DEV_TAG:
        return (
            extract_section(changelog, "Unreleased")
            or "No unreleased changelog entries yet."
        )
    parsed = parse_tag(tag)
    candidates = [tag]
    if parsed is not None and parsed[1]:
        candidates += [parsed[0], "Unreleased"]
    for name in candidates:
        body = extract_section(changelog, name)
        if body is not None:
            return body
    return None


def render_dev_notes(changelog_body, commit=None):
    short_sha = commit[:8] if commit else None
    suffix = f"{DEV_TAG}-{short_sha}" if short_sha else DEV_TAG
    base_url = (
        f"https://github.com/calvingunther66/Flipware/releases/download/{DEV_TAG}"
    )
    commit_line = (
        f"Built from `dev` commit [`{short_sha}`](https://github.com/calvingunther66/Flipware/commit/{commit}). "
        if commit
        else "Built from the latest `dev` commit. "
    )
    tgz_name = f"flipper-z-f7-update-{suffix}.tgz"
    zip_name = f"flipper-z-f7-update-{suffix}.zip"
    dfu_name = f"flipper-z-f7-full-{suffix}.dfu"
    sdk_name = f"flipper-z-f7-sdk-{suffix}.zip"
    return (
        f"> **Development build.** {commit_line}"
        "Expect bugs, and back up your SD card first.\n\n"
        "## ⬇️ Download\n"
        f">### [🐬 qFlipper / web installer package (.tgz)]({base_url}/{tgz_name})\n\n"
        f">### [📦 Zipped archive (.zip)]({base_url}/{zip_name})\n\n"
        "Other files in this build:\n"
        f"- [`{dfu_name}`]({base_url}/{dfu_name}): the whole firmware as one DFU image, "
        "for flashing in DFU mode (recovery)\n"
        f"- [`{sdk_name}`]({base_url}/{sdk_name}): the SDK for building apps against this build\n"
        "- Host sign-in desktop CLI (`flipware-auth`):\n"
        f"  - [`flipware-auth-macos.tar.gz`]({base_url}/flipware-auth-macos.tar.gz): "
        "macOS universal binary (Touch ID, `watch`, timed `grant`)\n"
        f"  - [`flipware-auth-windows.zip`]({base_url}/flipware-auth-windows.zip): "
        "Windows 64-bit standalone executable (Windows Hello, `watch`, timed `grant`)\n"
        f"  - [`flipware-auth-linux.tar.gz`]({base_url}/flipware-auth-linux.tar.gz): "
        "Linux x86_64 standalone executable + `70-flipware-hostauth.rules` udev rules "
        "(FIDO2 USB key, `watch`, timed `grant`)\n"
        f"- [`SHA256SUMS`]({base_url}/SHA256SUMS): checksums of all the files above. "
        "Check integrity with `sha256sum --check --ignore-missing SHA256SUMS` "
        "and verify official CI build provenance with "
        "`gh attestation verify <file> --owner calvingunther66`\n\n"
        "See all unreleased changes in [`CHANGELOG.md`](https://github.com/calvingunther66/Flipware/blob/dev/CHANGELOG.md#unreleased). "
        "Questions or problems: [open an issue](https://github.com/calvingunther66/Flipware/issues/new/choose).\n\n"
        "## 🚀 Changelog\n"
        f"{changelog_body}\n"
    )


def render_notes(template, tag, changelog_body, commit=None, include_vgm=False):
    if tag == DEV_TAG:
        return render_dev_notes(changelog_body, commit=commit)
    prerelease_note = ""
    if is_prerelease(tag):
        prerelease_note = (
            "> **Release candidate.** This is a test build for the next release. "
            "Expect rough edges, and back up your SD card first.\n\n"
        )
    vgm_asset_note = ""
    if include_vgm:
        vgm_asset_note = (
            f"- [`flipware-vgm-{tag}.uf2`]"
            f"(https://github.com/calvingunther66/Flipware/releases/download/{tag}/flipware-vgm-{tag}.uf2): "
            "matching Flipware Video Game Module firmware (`.uf2`) for desktop HDMI/USB streaming and coprocessor offload\n"
        )
    channel = "release-candidate" if is_prerelease(tag) else "release"
    return template.format(
        VERSION_TAG=tag,
        CHANNEL=channel,
        CHANGELOG=changelog_body,
        PRERELEASE_NOTE=prerelease_note,
        VGM_ASSET_NOTE=vgm_asset_note,
    )


def sha256sums(paths):
    """Return the text of a SHA256SUMS file (`sha256sum` format, bare file names)."""
    lines = []
    for path in sorted(paths, key=os.path.basename):
        digest = hashlib.sha256()
        with open(path, "rb") as f:
            for chunk in iter(lambda: f.read(1 << 20), b""):
                digest.update(chunk)
        lines.append(f"{digest.hexdigest()}  {os.path.basename(path)}\n")
    return "".join(lines)


def cmd_notes(args):
    if parse_tag(args.tag) is None:
        sys.exit(
            f"'{args.tag}' is not a release tag (expected flpw-001, flpw-001-rc1, or flpw-dev)."
        )
    with open(args.changelog, "r") as f:
        body = release_notes_body(f.read(), args.tag)
    if body is None:
        sys.exit(
            f"CHANGELOG.md has no section for {args.tag}. "
            f"Rename '## Unreleased' to '## {args.tag} - YYYY-MM-DD', merge it, and "
            "re-run the release job."
        )
    with open(args.template, "r") as f:
        template = f.read()
    with open(args.out, "w") as f:
        f.write(
            render_notes(
                template,
                args.tag,
                body,
                commit=args.commit,
                include_vgm=args.include_vgm,
            )
        )


def cmd_sums(args):
    with open(args.out, "w") as f:
        f.write(sha256sums(args.files))


def cmd_check_tag(args):
    if parse_tag(args.tag) is None:
        sys.exit(
            f"'{args.tag}' is not a release tag (expected flpw-001, flpw-001-rc1, or flpw-dev)."
        )


def validate_sha256(digest):
    """Return lowercase 64-character hex SHA-256 digest or raise ValueError."""
    if not isinstance(digest, str) or SHA256_RE.fullmatch(digest) is None:
        raise ValueError(
            f"Invalid SHA-256 digest '{digest}': expected 64 hexadecimal characters."
        )
    normalized = digest.lower()
    if normalized == ZERO_SHA256:
        raise ValueError(
            "Invalid SHA-256 digest: all-zero placeholder digest is not allowed."
        )
    return normalized


def read_vgm_pin(path):
    """Return (tag, sha256) or (None, None) from `path`, ignoring comments and blank lines."""
    try:
        with open(path, "r") as f:
            raw = f.read()
    except OSError as exc:
        raise ValueError(f"Could not read VGM tag file '{path}': {exc}") from exc

    entries = []
    for line in raw.splitlines():
        cleaned = line.split("#", 1)[0].strip()
        if cleaned:
            entries.append(cleaned)

    if not entries:
        raise ValueError(
            f"VGM tag file '{path}' does not specify a release tag and SHA-256 digest."
        )
    if len(entries) > 1:
        raise ValueError(
            f"VGM tag file '{path}' must contain a single '<tag> <sha256>' entry or '{VGM_UNCONFIGURED_SENTINEL}'."
        )

    parts = entries[0].split()
    if parts == [VGM_UNCONFIGURED_SENTINEL]:
        return None, None
    if len(parts) != 2:
        raise ValueError(
            f"VGM tag file '{path}' must contain '<tag> <64-hex-sha256>' or '{VGM_UNCONFIGURED_SENTINEL}'."
        )

    tag, digest = parts
    if tag.lower() == VGM_UNCONFIGURED_SENTINEL or VGM_TAG_RE.fullmatch(tag) is None:
        raise ValueError(f"Invalid VGM release tag '{tag}' in '{path}'.")
    return tag, validate_sha256(digest)


def read_vgm_tag(path):
    """Return the pinned VGM release tag from `path`, requiring a valid SHA-256 pin."""
    return read_vgm_pin(path)[0]


def read_vgm_sha256(path):
    """Return the pinned VGM .uf2 SHA-256 digest from `path`."""
    return read_vgm_pin(path)[1]


def verify_sha256(path, expected_sha256):
    """Verify `path` matches `expected_sha256` (64-char hex), raising ValueError on mismatch."""
    expected = validate_sha256(expected_sha256)
    digest = hashlib.sha256()
    try:
        with open(path, "rb") as f:
            for chunk in iter(lambda: f.read(1 << 20), b""):
                digest.update(chunk)
    except OSError as exc:
        raise ValueError(
            f"Could not read '{path}' for SHA-256 verification: {exc}"
        ) from exc
    actual = digest.hexdigest()
    if not hmac.compare_digest(actual, expected):
        raise ValueError(
            f"SHA-256 mismatch for '{path}': expected {expected}, got {actual}."
        )
    return actual


def cmd_is_prerelease(args):
    print("true" if is_prerelease(args.tag) else "false")


def verify_catalog(catalog_dir, expected_tag=None):
    """Verify catalog.json and every listed .fap file's SHA-256 digest in `catalog_dir`."""
    catalog_path = os.path.join(catalog_dir, "catalog.json")
    if not os.path.isfile(catalog_path):
        raise ValueError(f"Missing catalog.json in '{catalog_dir}'.")
    try:
        with open(catalog_path, "r", encoding="utf-8") as f:
            catalog = json.load(f)
    except (OSError, json.JSONDecodeError) as exc:
        raise ValueError(f"Failed to parse '{catalog_path}': {exc}") from exc

    if not isinstance(catalog, dict):
        raise ValueError(f"'{catalog_path}' must contain a JSON object.")
    if catalog.get("schema_version") != 1:
        raise ValueError(
            f"Unsupported catalog schema_version: {catalog.get('schema_version')!r}"
        )
    if expected_tag is not None and catalog.get("tag") != expected_tag:
        raise ValueError(
            f"Catalog tag mismatch: expected {expected_tag!r}, got {catalog.get('tag')!r}"
        )

    apps = catalog.get("apps")
    if not isinstance(apps, list) or not apps:
        raise ValueError(f"Catalog '{catalog_path}' contains zero apps.")

    expected_files = set()
    for entry in apps:
        if not isinstance(entry, dict):
            raise ValueError(f"Invalid catalog app entry: {entry!r}")
        filename = entry.get("file")
        if not isinstance(filename, str) or not FAP_NAME_RE.fullmatch(filename):
            raise ValueError(f"Invalid catalog .fap filename: {filename!r}")
        if filename in expected_files:
            raise ValueError(f"Duplicate catalog .fap filename: {filename!r}")
        expected_files.add(filename)

        expected_sha256 = entry.get("sha256")
        if not isinstance(expected_sha256, str) or not SHA256_RE.fullmatch(
            expected_sha256
        ):
            raise ValueError(
                f"Invalid sha256 digest for {filename!r}: {expected_sha256!r}"
            )

        fap_path = os.path.join(catalog_dir, filename)
        if not os.path.isfile(fap_path):
            raise ValueError(f"Catalog lists missing .fap file: {filename!r}")

        sha = hashlib.sha256()
        md5 = hashlib.md5()
        size = 0
        with open(fap_path, "rb") as f:
            for chunk in iter(lambda: f.read(1 << 20), b""):
                size += len(chunk)
                sha.update(chunk)
                md5.update(chunk)

        actual_sha256 = sha.hexdigest()
        if actual_sha256 != expected_sha256:
            raise ValueError(
                f"SHA-256 mismatch for {filename}: expected {expected_sha256}, got {actual_sha256}"
            )
        if "size" in entry and entry["size"] != size:
            raise ValueError(
                f"Size mismatch for {filename}: expected {entry['size']}, got {size}"
            )
        if "md5" in entry:
            expected_md5 = entry["md5"]
            if not isinstance(expected_md5, str) or not MD5_RE.fullmatch(expected_md5):
                raise ValueError(
                    f"Invalid md5 digest for {filename!r}: {expected_md5!r}"
                )
            actual_md5 = md5.hexdigest()
            if actual_md5 != expected_md5:
                raise ValueError(
                    f"MD5 mismatch for {filename}: expected {expected_md5}, got {actual_md5}"
                )

    actual_faps = {name for name in os.listdir(catalog_dir) if name.endswith(".fap")}
    unexpected = sorted(actual_faps - expected_files)
    if unexpected:
        raise ValueError(
            f"Unexpected unlisted .fap file(s) in '{catalog_dir}': {unexpected}"
        )

    return catalog


def cmd_verify_catalog(args):
    try:
        catalog = verify_catalog(args.dir, expected_tag=args.tag)
    except ValueError as exc:
        sys.exit(str(exc))
    print(f"Verified catalog.json ({len(catalog['apps'])} app(s)) in {args.dir}")


def cmd_vgm_tag(args):
    try:
        tag = read_vgm_tag(args.file)
    except ValueError as exc:
        sys.exit(str(exc))
    print(tag if tag is not None else VGM_UNCONFIGURED_SENTINEL)


def cmd_vgm_sha256(args):
    try:
        digest = read_vgm_sha256(args.file)
    except ValueError as exc:
        sys.exit(str(exc))
    if digest is None:
        sys.exit(
            f"VGM tag file '{args.file}' is set to '{VGM_UNCONFIGURED_SENTINEL}'; "
            "no SHA-256 digest is pinned."
        )
    print(digest)


def cmd_verify_sha256(args):
    try:
        verify_sha256(args.file, args.expected)
    except ValueError as exc:
        sys.exit(str(exc))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = parser.add_subparsers(dest="command", required=True)

    p = sub.add_parser("notes")
    p.add_argument("--tag", required=True)
    p.add_argument("--changelog", required=True)
    p.add_argument("--template", required=True)
    p.add_argument("--out", required=True)
    p.add_argument("--commit", default=None)
    p.add_argument("--include-vgm", action="store_true")
    p.set_defaults(func=cmd_notes)

    p = sub.add_parser("sums")
    p.add_argument("--out", required=True)
    p.add_argument("files", nargs="+")
    p.set_defaults(func=cmd_sums)

    p = sub.add_parser("check-tag")
    p.add_argument("tag")
    p.set_defaults(func=cmd_check_tag)

    p = sub.add_parser("is-prerelease")
    p.add_argument("tag")
    p.set_defaults(func=cmd_is_prerelease)

    p = sub.add_parser("vgm-tag")
    p.add_argument("--file", required=True)
    p.set_defaults(func=cmd_vgm_tag)

    p = sub.add_parser("vgm-sha256")
    p.add_argument("--file", required=True)
    p.set_defaults(func=cmd_vgm_sha256)

    p = sub.add_parser("verify-sha256")
    p.add_argument("--expected", required=True)
    p.add_argument("file")
    p.set_defaults(func=cmd_verify_sha256)

    p = sub.add_parser("verify-catalog")
    p.add_argument("--dir", required=True)
    p.add_argument("--tag", default=None)
    p.set_defaults(func=cmd_verify_catalog)

    args = parser.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
