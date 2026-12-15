#!/usr/bin/env python3
"""Verify that a candidate api_symbols.csv is an ABI superset of a baseline CSV.

Used in CI to guarantee that Flipware exports every active symbol from Official
Firmware sharing the same API major version, with matching parameter lists and
return types (allowing explicitly documented ARM EABI void-to-pointer return
widenings such as widget_add_text_box_element).

Usage:
  python3 scripts/check_abi_superset.py --baseline OFW_CSV --candidate FLIPWARE_CSV
"""

import argparse
import csv
import re
import sys
from pathlib import Path
from typing import NamedTuple


class ApiSymbol(NamedTuple):
    entry: str
    name: str
    type: str
    params: str


# Documented ARM EABI return-type widenings where Flipware returns a pointer
# while Official Firmware returns void. On ARM EABI, callers compiled for void
# ignore scratch register r0, so returning a pointer remains binary-compatible.
DEFAULT_ALLOWED_RETURN_WIDENINGS: dict[str, tuple[str, str]] = {
    "widget_add_text_box_element": ("void", "WidgetElement*"),
}


def parse_version(version_str: str) -> tuple[int, int]:
    match = re.fullmatch(r"(\d+)\.(\d+)", version_str.strip())
    if not match:
        raise ValueError(f"Invalid API version string: {version_str!r}")
    return int(match.group(1)), int(match.group(2))


def load_api_symbols(csv_path: Path) -> tuple[tuple[int, int], dict[tuple[str, str], ApiSymbol]]:
    """Return ((major, minor), {(entry, name): ApiSymbol}) for active symbols."""
    version: tuple[int, int] | None = None
    symbols: dict[tuple[str, str], ApiSymbol] = {}

    with csv_path.open("r", encoding="utf-8", newline="") as handle:
        reader = csv.DictReader(handle)
        required = {"entry", "status", "name", "type", "params"}
        if not reader.fieldnames or not required.issubset(reader.fieldnames):
            raise ValueError(f"{csv_path}: missing required CSV columns {sorted(required)}")

        for row in reader:
            entry = (row["entry"] or "").strip()
            status = (row["status"] or "").strip()
            name = (row["name"] or "").strip()
            sym_type = (row["type"] or "").strip()
            params = (row["params"] or "").strip()

            if entry == "Version":
                version = parse_version(name)
            elif entry in ("Function", "Variable") and status == "+":
                symbols[(entry, name)] = ApiSymbol(
                    entry=entry,
                    name=name,
                    type=sym_type,
                    params=params,
                )

    if version is None:
        raise ValueError(f"{csv_path}: missing Version row")

    return version, symbols


def is_allowed_return_widening(
    name: str,
    baseline_ret: str,
    candidate_ret: str,
    allowed_widenings: dict[str, tuple[str, str]],
) -> bool:
    """Return True iff name is explicitly allowlisted for void -> pointer widening."""
    expected = allowed_widenings.get(name)
    if expected is None:
        return False
    allowed_from, allowed_to = expected
    return (
        baseline_ret == "void"
        and candidate_ret.endswith("*")
        and baseline_ret == allowed_from
        and candidate_ret == allowed_to
    )


def check_abi_superset(
    baseline_csv: Path,
    candidate_csv: Path,
    allowed_widenings: dict[str, tuple[str, str]] | None = None,
) -> tuple[bool, list[str], str]:
    """Compare candidate against baseline.

    Returns (skipped, errors, summary):
      - skipped is True when major API versions differ (superset check does not apply).
      - errors is a list of ABI incompatibility strings (empty on pass).
      - summary is a human-readable status message.
    """
    if allowed_widenings is None:
        allowed_widenings = DEFAULT_ALLOWED_RETURN_WIDENINGS

    base_ver, base_syms = load_api_symbols(baseline_csv)
    cand_ver, cand_syms = load_api_symbols(candidate_csv)

    base_ver_str = f"{base_ver[0]}.{base_ver[1]}"
    cand_ver_str = f"{cand_ver[0]}.{cand_ver[1]}"

    if base_ver[0] != cand_ver[0]:
        return (
            True,
            [],
            f"SKIP: major API versions differ (baseline {base_ver_str}, candidate {cand_ver_str})",
        )

    errors: list[str] = []

    for key in sorted(base_syms):
        base_sym = base_syms[key]
        cand_sym = cand_syms.get(key)
        if cand_sym is None:
            errors.append(
                f"missing active {base_sym.entry} {base_sym.name} "
                f"(baseline {base_ver_str}: {base_sym.type}({base_sym.params}))"
            )
            continue

        if base_sym.entry == "Variable":
            if base_sym.type != cand_sym.type:
                errors.append(
                    f"Variable {base_sym.name} type mismatch: "
                    f"baseline={base_sym.type!r}, candidate={cand_sym.type!r}"
                )
        else:
            if base_sym.params != cand_sym.params:
                errors.append(
                    f"Function {base_sym.name} params mismatch: "
                    f"baseline=({base_sym.params}), candidate=({cand_sym.params})"
                )
            if base_sym.type != cand_sym.type and not is_allowed_return_widening(
                base_sym.name, base_sym.type, cand_sym.type, allowed_widenings
            ):
                errors.append(
                    f"Function {base_sym.name} return type mismatch: "
                    f"baseline={base_sym.type!r}, candidate={cand_sym.type!r}"
                )

    if errors:
        summary = (
            f"FAIL: candidate API {cand_ver_str} is not an ABI superset of "
            f"baseline API {base_ver_str} ({len(errors)} error(s))"
        )
    else:
        summary = (
            f"OK: candidate API {cand_ver_str} exports all {len(base_syms)} active "
            f"symbols from baseline API {base_ver_str}"
        )
    return False, errors, summary


def parse_widening_arg(raw: str) -> tuple[str, tuple[str, str]]:
    if ":" not in raw or "->" not in raw:
        raise argparse.ArgumentTypeError(
            f"Expected NAME:OLD_RET->NEW_RET, got {raw!r}"
        )
    name, mapping = raw.split(":", 1)
    old_ret, new_ret = mapping.split("->", 1)
    name = name.strip()
    old_ret = old_ret.strip()
    new_ret = new_ret.strip()
    if not name or not old_ret or not new_ret:
        raise argparse.ArgumentTypeError(
            f"Expected NAME:OLD_RET->NEW_RET, got {raw!r}"
        )
    return name, (old_ret, new_ret)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--baseline",
        type=Path,
        required=True,
        help="Path to baseline (Official Firmware) api_symbols.csv",
    )
    parser.add_argument(
        "--candidate",
        type=Path,
        required=True,
        help="Path to candidate (Flipware) api_symbols.csv",
    )
    parser.add_argument(
        "--allow-return-widening",
        action="append",
        type=parse_widening_arg,
        default=None,
        help="Additional allowed void->pointer return widening as NAME:void->Type*",
    )
    args = parser.parse_args(argv)

    allowed = dict(DEFAULT_ALLOWED_RETURN_WIDENINGS)
    if args.allow_return_widening:
        for name, pair in args.allow_return_widening:
            allowed[name] = pair

    try:
        skipped, errors, summary = check_abi_superset(
            args.baseline, args.candidate, allowed
        )
    except (OSError, ValueError) as exc:
        print(f"::error::{exc}", file=sys.stderr)
        return 1

    if skipped:
        print(f"::warning title=ABI superset check skipped::{summary}")
        return 0

    if errors:
        for err in errors:
            print(f"::error::{err}", file=sys.stderr)
        print(summary, file=sys.stderr)
        return 1

    print(summary)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
