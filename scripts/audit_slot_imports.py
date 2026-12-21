#!/usr/bin/env python3
"""Audit bundled apps across main, system, and external for slot library imports.

Scans application manifests and C/C++ sources against targets/f7/api_symbols.csv
for imports from the three candidate module-slot libraries (`nfc`, `subghz`,
`lfrfid`) and reports every app that imports two or more of them.
"""

import argparse
import csv
import json
import pathlib
import re
import sys

GROUPS = ("nfc", "subghz", "lfrfid")
DEFAULT_ROOTS = (
    "applications/main",
    "applications/system",
    "applications/external",
)
SRC_EXTS = {".c", ".cpp", ".cc", ".h", ".hpp"}
COMMENT_RE = re.compile(r"//.*?$|/\*.*?\*/", re.S | re.M)
INCLUDE_RE = re.compile(r'#\s*include\s*[<"]([^>"]+)[>"]')
TOKEN_RE = re.compile(r"\b([A-Za-z_][A-Za-z0-9_]*)\b")
FUNC_DECL_RE = re.compile(r"(?<!\(\*)\b([A-Za-z_][A-Za-z0-9_]*)\s*\(")
EXTERN_VAR_RE = re.compile(
    r"\bextern\b[^;{]*?\b([A-Za-z_][A-Za-z0-9_]*)\s*(?:\[[^\]]*\])?\s*;"
)
GENERIC_EXCLUDE = {
    "free",
    "malloc",
    "calloc",
    "realloc",
    "random",
    "abs",
    "min",
    "max",
}


def _strip_brace_bodies(text: str) -> str:
    """Drop balanced `{ ... }` bodies while keeping declarations inside `extern "C" { ... }`."""
    text = re.sub(r'\bextern\s+"C"\s*\{', "", text)
    out: list[str] = []
    depth = 0
    for ch in text:
        if ch == "{":
            if depth == 0:
                out.append(";")
            depth += 1
        elif ch == "}":
            if depth > 0:
                depth -= 1
        elif depth == 0:
            out.append(ch)
    return "".join(out)


def load_api_symbol_groups(root: pathlib.Path, csv_path: pathlib.Path, groups=GROUPS):
    """Map exported API symbols in api_symbols.csv to slot library groups."""
    with open(csv_path, newline="", encoding="utf-8") as f:
        rows = list(csv.DictReader(f))

    api_funcs = {
        r["name"] for r in rows if r["entry"] == "Function" and r["status"] == "+"
    }
    api_vars = {
        r["name"] for r in rows if r["entry"] == "Variable" and r["status"] == "+"
    }
    all_api = api_funcs | api_vars

    sym_to_groups: dict[str, set[str]] = {}
    for group in groups:
        lib_dir = root / "lib" / group
        if not lib_dir.is_dir():
            continue
        for hdr in sorted(lib_dir.rglob("*")):
            if not hdr.is_file() or hdr.suffix not in (".h", ".hpp"):
                continue
            text = COMMENT_RE.sub("", hdr.read_text(encoding="utf-8", errors="replace"))
            text = _strip_brace_bodies(text)
            for match in FUNC_DECL_RE.finditer(text):
                sym = match.group(1)
                if sym in api_funcs and sym not in GENERIC_EXCLUDE:
                    sym_to_groups.setdefault(sym, set()).add(group)
            for match in EXTERN_VAR_RE.finditer(text):
                sym = match.group(1)
                if sym in api_vars:
                    sym_to_groups.setdefault(sym, set()).add(group)

    for sym in all_api:
        for group in groups:
            if sym.startswith(f"{group}_") and sym not in sym_to_groups:
                sym_to_groups.setdefault(sym, set()).add(group)

    return sym_to_groups


def _extract_app_ids(fam_path: pathlib.Path) -> list[str]:
    text = fam_path.read_text(encoding="utf-8", errors="replace")
    return re.findall(r'appid\s*=\s*"([^"]+)"', text)


def _header_group(include_path: str, groups=GROUPS) -> str | None:
    norm = include_path.replace("\\", "/").lstrip("./")
    for group in groups:
        if norm.startswith(f"lib/{group}/") or norm.startswith(f"{group}/"):
            return group
    return None


def scan_app_dir(
    app_dir: pathlib.Path,
    sym_to_groups: dict[str, set[str]],
    groups=GROUPS,
) -> dict[str, dict[str, list[str]]]:
    """Return {group: {'headers': [...], 'symbols': [...]}} used by app_dir."""
    evidence: dict[str, dict[str, set[str]]] = {}
    for src in sorted(app_dir.rglob("*")):
        if not src.is_file() or src.suffix not in SRC_EXTS:
            continue
        text = COMMENT_RE.sub("", src.read_text(encoding="utf-8", errors="replace"))
        for inc in INCLUDE_RE.findall(text):
            grp = _header_group(inc, groups)
            if grp is not None:
                entry = evidence.setdefault(grp, {"headers": set(), "symbols": set()})
                entry["headers"].add(inc)
        for tok in set(TOKEN_RE.findall(text)):
            if tok in sym_to_groups:
                for grp in sym_to_groups[tok]:
                    entry = evidence.setdefault(
                        grp, {"headers": set(), "symbols": set()}
                    )
                    entry["symbols"].add(tok)

    fam_path = app_dir / "application.fam"
    if fam_path.is_file():
        fam_text = fam_path.read_text(encoding="utf-8", errors="replace")
        for lib_list in re.findall(r"fap_libs\s*=\s*\[([^\]]*)\]", fam_text):
            for lib_name in re.findall(r'"([^"]+)"', lib_list):
                if lib_name in groups:
                    entry = evidence.setdefault(
                        lib_name, {"headers": set(), "symbols": set()}
                    )
                    entry["headers"].add(f"fap_libs:{lib_name}")

    return {
        grp: {
            "headers": sorted(vals["headers"]),
            "symbols": sorted(vals["symbols"]),
        }
        for grp, vals in sorted(evidence.items())
    }


def audit_repo(
    root: pathlib.Path,
    csv_path: pathlib.Path,
    roots=DEFAULT_ROOTS,
    groups=GROUPS,
) -> dict:
    """Audit all app manifests under roots and return structured findings."""
    sym_to_groups = load_api_symbol_groups(root, csv_path, groups)
    apps = []
    for rel_root in roots:
        base = root / rel_root
        if not base.is_dir():
            continue
        for fam in sorted(base.glob("*/application.fam")):
            app_dir = fam.parent
            ev = scan_app_dir(app_dir, sym_to_groups, groups)
            apps.append(
                {
                    "path": app_dir.relative_to(root).as_posix(),
                    "root": rel_root,
                    "appids": _extract_app_ids(fam),
                    "groups": sorted(ev.keys()),
                    "evidence": ev,
                }
            )

    by_group = {g: [a["path"] for a in apps if g in a["groups"]] for g in groups}
    multi = [a for a in apps if len(a["groups"]) >= 2]
    return {
        "total_apps": len(apps),
        "roots": list(roots),
        "groups": list(groups),
        "group_symbol_counts": {
            g: sum(1 for v in sym_to_groups.values() if g in v) for g in groups
        },
        "by_group": by_group,
        "multi_library_apps": multi,
        "apps": apps,
    }


def format_text(report: dict) -> str:
    lines = [
        f"Scanned {report['total_apps']} app directories across {', '.join(report['roots'])}",
        "Library usage counts:",
    ]
    for grp in report["groups"]:
        lines.append(
            f"  {grp:8s}: {len(report['by_group'][grp]):3d} app(s) "
            f"({report['group_symbol_counts'][grp]} API symbols mapped)"
        )
    multi = report["multi_library_apps"]
    lines.append(f"Apps importing >= 2 slot candidate libraries: {len(multi)}")
    for app in multi:
        ev_parts = []
        for grp in app["groups"]:
            ev = app["evidence"][grp]
            samples = ev["headers"][:2] or ev["symbols"][:2]
            ev_parts.append(f"{grp}({', '.join(samples)})")
        lines.append(
            f"  - {app['path']} [{', '.join(app['groups'])}]: {'; '.join(ev_parts)}"
        )
    return "\n".join(lines)


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--root",
        type=pathlib.Path,
        default=pathlib.Path(__file__).resolve().parent.parent,
        help="Repository root directory",
    )
    parser.add_argument(
        "--csv",
        type=pathlib.Path,
        default=None,
        help="Path to api_symbols.csv (default: <root>/targets/f7/api_symbols.csv)",
    )
    parser.add_argument(
        "--roots",
        nargs="+",
        default=list(DEFAULT_ROOTS),
        help="App root directories relative to --root",
    )
    parser.add_argument("--json", type=pathlib.Path, help="Write JSON report")
    parser.add_argument(
        "--fail-on-multi",
        action="store_true",
        help="Exit 1 if any app uses >= 2 slot candidate libraries",
    )
    args = parser.parse_args(argv)

    root = args.root.resolve()
    csv_path = (args.csv or (root / "targets/f7/api_symbols.csv")).resolve()
    report = audit_repo(root, csv_path, roots=args.roots)

    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")

    print(format_text(report))
    if args.fail_on_multi and report["multi_library_apps"]:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
