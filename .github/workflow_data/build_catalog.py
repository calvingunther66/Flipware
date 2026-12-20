#!/usr/bin/env python3
"""Build curated open-source .fap apps against a Flipware release SDK and emit catalog.json.

Usage:
  build_catalog.py --tag TAG --api-csv targets/f7/api_symbols.csv \
    --manifest .github/workflow_data/catalog_apps.json --out-dir release-files \
    (--sdk release-files/flipper-z-f7-sdk-TAG.zip | --prebuilt-dir DIR)
"""

import argparse
import datetime
import hashlib
import json
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

FAP_NAME_RE = re.compile(r"^[A-Za-z0-9._-]+\.fap$")
SAFE_SEG_RE = re.compile(r"^[A-Za-z0-9 _-]+$")
COMMIT_SHA_RE = re.compile(r"^[0-9a-f]{40}$")
ALLOWED_CATEGORIES = {
    "Sub-GHz",
    "RFID",
    "NFC",
    "Infrared",
    "GPIO",
    "iButton",
    "USB",
    "Games",
    "Media",
    "Tools",
    "Bluetooth",
}


def read_api_version(api_csv: Path) -> str:
    lines = api_csv.read_text(encoding="utf-8").splitlines()
    if len(lines) < 2:
        raise ValueError(f"{api_csv} has fewer than 2 lines")
    parts = [p.strip() for p in lines[1].split(",")]
    if (
        len(parts) < 3
        or parts[0] != "Version"
        or not re.fullmatch(r"\d+\.\d+", parts[2])
    ):
        raise ValueError(f"Unexpected API version line in {api_csv}:L2: {lines[1]!r}")
    return parts[2]


def file_hashes(path: Path) -> tuple[int, str, str]:
    sha = hashlib.sha256()
    md5 = hashlib.md5()
    size = 0
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            size += len(chunk)
            sha.update(chunk)
            md5.update(chunk)
    return size, sha.hexdigest(), md5.hexdigest()


def validate_manifest_app(entry: dict) -> None:
    required = (
        "id",
        "name",
        "category",
        "sd_category",
        "version",
        "description",
        "repo",
        "ref",
        "fap_name",
    )
    for key in required:
        if not entry.get(key) or not isinstance(entry[key], str):
            raise ValueError(
                f"Catalog app entry missing required string field {key!r}: {entry!r}"
            )
    if not FAP_NAME_RE.fullmatch(entry["fap_name"]):
        raise ValueError(f"Invalid fap_name {entry['fap_name']!r}")
    if not SAFE_SEG_RE.fullmatch(entry["sd_category"]):
        raise ValueError(f"Invalid sd_category {entry['sd_category']!r}")
    if entry["category"] not in ALLOWED_CATEGORIES:
        raise ValueError(f"Unsupported category {entry['category']!r}")
    if not entry["repo"].startswith("https://github.com/"):
        raise ValueError(
            f"Only open-source GitHub repositories are allowed: {entry['repo']!r}"
        )
    if not COMMIT_SHA_RE.fullmatch(entry["ref"]):
        raise ValueError(
            f"Catalog app ref must be a 40-character lowercase hex commit SHA: {entry['ref']!r}"
        )


# uFBT refuses a direct SDK URL without a hardware target ("HW target must be
# specified when using direct SDK URL"), so the target is always passed.
SDK_HW_TARGET = "f7"


def ufbt_update_command(sdk_zip: Path) -> list[str]:
    """Return the `ufbt update` command that deploys a local release SDK zip."""
    return [
        "ufbt",
        "update",
        f"--hw-target={SDK_HW_TARGET}",
        f"--url={sdk_zip.resolve().as_uri()}",
    ]


def build_fap_with_ufbt(entry: dict, work_dir: Path) -> Path:
    repo_dir = work_dir / entry["id"]
    ref = entry.get("ref")
    if not isinstance(ref, str) or not COMMIT_SHA_RE.fullmatch(ref):
        raise ValueError(
            f"Catalog app ref must be a 40-character lowercase hex commit SHA: {ref!r}"
        )
    repo_dir.mkdir(parents=True, exist_ok=True)
    subprocess.run(["git", "init"], cwd=repo_dir, check=True)
    subprocess.run(
        ["git", "remote", "add", "origin", entry["repo"]], cwd=repo_dir, check=True
    )
    subprocess.run(
        ["git", "fetch", "--depth", "1", "origin", ref], cwd=repo_dir, check=True
    )
    subprocess.run(["git", "checkout", "FETCH_HEAD"], cwd=repo_dir, check=True)
    app_dir = repo_dir / (entry.get("app_dir") or ".")
    if not app_dir.is_dir():
        # Raise RuntimeError (not FileNotFoundError from subprocess) so that
        # --allow-partial turns a stale manifest entry into a warning.
        raise RuntimeError(
            f"{entry['repo']}@{ref} has no app folder {entry.get('app_dir') or '.'!r} for {entry['id']}"
        )
    subprocess.run(["ufbt"], cwd=app_dir, check=True)
    dist_dir = app_dir / "dist"
    faps = list(dist_dir.glob("*.fap")) if dist_dir.is_dir() else []
    if not faps:
        faps = list(app_dir.rglob("*.fap"))
    if not faps:
        raise RuntimeError(f"ufbt produced no .fap file for {entry['id']} in {app_dir}")
    # Prefer exact fap_name match if multiple .fap files exist.
    for candidate in faps:
        if candidate.name == entry["fap_name"]:
            return candidate
    return faps[0]


def generate_catalog(
    *,
    tag: str,
    api_version: str,
    manifest_apps: list[dict],
    out_dir: Path,
    sdk_path: Path | None = None,
    prebuilt_dir: Path | None = None,
    allow_partial: bool = False,
) -> dict:
    out_dir.mkdir(parents=True, exist_ok=True)
    for entry in manifest_apps:
        validate_manifest_app(entry)

    catalog_apps: list[dict] = []
    if prebuilt_dir is not None:
        for entry in manifest_apps:
            src = prebuilt_dir / entry["fap_name"]
            if not src.is_file():
                if allow_partial:
                    print(
                        f"warning: skipping {entry['id']}: {src} not found",
                        file=sys.stderr,
                    )
                    continue
                raise FileNotFoundError(
                    f"Missing prebuilt .fap for {entry['id']}: {src}"
                )
            dest = out_dir / entry["fap_name"]
            if src.resolve() != dest.resolve():
                shutil.copy2(src, dest)
            size, sha256, md5 = file_hashes(dest)
            catalog_apps.append(
                {
                    "id": entry["id"],
                    "alias": entry.get("alias") or entry["id"],
                    "name": entry["name"],
                    "category": entry["category"],
                    "sd_category": entry["sd_category"],
                    "version": entry["version"],
                    "api_version": api_version,
                    "description": entry["description"],
                    "file": entry["fap_name"],
                    "size": size,
                    "sha256": sha256,
                    "md5": md5,
                    "source": "flipware",
                    "source_url": entry.get("source_url") or entry["repo"],
                    "license": entry.get("license") or "GPL-3.0",
                }
            )
    else:
        if sdk_path is None or not sdk_path.is_file():
            raise FileNotFoundError(f"Release SDK zip not found: {sdk_path}")
        sdk_abs = sdk_path.resolve()
        subprocess.run(ufbt_update_command(sdk_abs), check=True)
        with tempfile.TemporaryDirectory(prefix="flipware-catalog-") as tmp:
            work_dir = Path(tmp)
            for entry in manifest_apps:
                try:
                    built = build_fap_with_ufbt(entry, work_dir)
                except (subprocess.CalledProcessError, RuntimeError) as exc:
                    if allow_partial:
                        print(
                            f"::warning::Failed to build {entry['id']}: {exc}",
                            file=sys.stderr,
                        )
                        continue
                    raise
                dest = out_dir / entry["fap_name"]
                shutil.copy2(built, dest)
                size, sha256, md5 = file_hashes(dest)
                catalog_apps.append(
                    {
                        "id": entry["id"],
                        "alias": entry.get("alias") or entry["id"],
                        "name": entry["name"],
                        "category": entry["category"],
                        "sd_category": entry["sd_category"],
                        "version": entry["version"],
                        "api_version": api_version,
                        "description": entry["description"],
                        "file": entry["fap_name"],
                        "size": size,
                        "sha256": sha256,
                        "md5": md5,
                        "source": "flipware",
                        "source_url": entry.get("source_url") or entry["repo"],
                        "license": entry.get("license") or "GPL-3.0",
                    }
                )

    if not catalog_apps:
        raise RuntimeError(
            f"Catalog build for {tag} produced zero apps; refusing to emit an empty catalog.json"
        )

    sdk_asset_name = (
        sdk_path.name if sdk_path is not None else f"flipper-z-f7-sdk-{tag}.zip"
    )
    catalog = {
        "schema_version": 1,
        "tag": tag,
        "api_version": api_version,
        "sdk_asset": sdk_asset_name,
        "generated_at": datetime.datetime.now(datetime.timezone.utc)
        .replace(microsecond=0)
        .isoformat()
        .replace("+00:00", "Z"),
        "apps": catalog_apps,
    }
    catalog_path = out_dir / "catalog.json"
    catalog_path.write_text(json.dumps(catalog, indent=2) + "\n", encoding="utf-8")
    return catalog


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--tag", required=True, help="Release tag (e.g. flpw-003)")
    parser.add_argument(
        "--api-csv", type=Path, required=True, help="Path to targets/f7/api_symbols.csv"
    )
    parser.add_argument(
        "--manifest", type=Path, required=True, help="Path to catalog_apps.json"
    )
    parser.add_argument(
        "--out-dir",
        type=Path,
        required=True,
        help="Output directory for catalog.json and .fap files",
    )
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--sdk", type=Path, help="Path to flipper-z-f7-sdk-<tag>.zip")
    mode.add_argument(
        "--prebuilt-dir", type=Path, help="Directory of prebuilt .fap files (for tests)"
    )
    parser.add_argument(
        "--allow-partial",
        action="store_true",
        help="Warn and continue if an individual external app fails to build",
    )
    args = parser.parse_args(argv)

    api_version = read_api_version(args.api_csv)
    manifest = json.loads(args.manifest.read_text(encoding="utf-8"))
    apps = manifest.get("apps")
    if not isinstance(apps, list) or not apps:
        raise ValueError(f"{args.manifest} has no apps list")

    catalog = generate_catalog(
        tag=args.tag,
        api_version=api_version,
        manifest_apps=apps,
        out_dir=args.out_dir,
        sdk_path=args.sdk,
        prebuilt_dir=args.prebuilt_dir,
        allow_partial=args.allow_partial,
    )
    print(
        f"Built catalog.json for {args.tag} (API {api_version}) with {len(catalog['apps'])} app(s)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
