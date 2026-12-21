"""Checks that the MenuStyle enum in lib/momentum/settings.h, the plugin table
in applications/services/gui/modules/menu.c, the plugin sources under
applications/services/gui/modules/menu_styles/, and the App() entries in
applications/services/gui/application.fam all agree.

Run it with tests/host/menu_styles/run.sh; it needs nothing but Python 3.
"""

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[3]
SETTINGS_H = ROOT / "lib/momentum/settings.h"
GUI_DIR = ROOT / "applications/services/gui"
MENU_C = GUI_DIR / "modules/menu.c"
PLUGIN_DIR = GUI_DIR / "modules/menu_styles"
FAM = GUI_DIR / "application.fam"

errors = []


def fail(message):
    errors.append(message)


def parse_enum():
    text = SETTINGS_H.read_text()
    m = re.search(r"typedef enum \{([^}]*)\}\s*MenuStyle;", text, re.S)
    if not m:
        fail("MenuStyle enum not found in lib/momentum/settings.h")
        return []
    entries = []
    for line in m.group(1).splitlines():
        line = line.split("//", 1)[0].strip().rstrip(",")
        if not line:
            continue
        if line == "MenuStyleCount":
            break
        entries.append(line)
    return entries


def parse_table():
    text = MENU_C.read_text()
    m = re.search(
        r"static const char\* const menu_style_plugin_names\[MenuStyleCount\] = \{(.*?)\};",
        text,
        re.S,
    )
    if not m:
        fail("menu_style_plugin_names table not found in menu.c")
        return {}
    table = {}
    for match in re.finditer(r"\[(\w+)\]\s*=\s*(NULL|\"([^\"]+)\")", m.group(1)):
        enum_name = match.group(1)
        val = None if match.group(2) == "NULL" else match.group(3)
        if enum_name in table:
            fail(f"duplicate table entry for {enum_name}")
        table[enum_name] = val
    return table


def parse_fam():
    text = FAM.read_text()
    gui_app = None
    plugins = {}
    for block in re.findall(r"App\((.*?)\n\)", text, re.S):
        appid_m = re.search(r'appid="([^"]+)"', block)
        if not appid_m:
            continue
        appid = appid_m.group(1)
        if appid == "gui":
            sources_m = re.search(r"sources=\[(.*?)\]", block, re.S)
            sdk_m = re.search(r"sdk_headers=\[(.*?)\]", block, re.S)
            sources = re.findall(r'"([^"]+)"', sources_m.group(1)) if sources_m else []
            sdk_headers = re.findall(r'"([^"]+)"', sdk_m.group(1)) if sdk_m else []
            gui_app = {"sources": sources, "sdk_headers": sdk_headers}
        elif appid.startswith("menu_style_"):
            entry_m = re.search(r'entry_point="([^"]+)"', block)
            sources_m = re.search(r"sources=\[(.*?)\]", block, re.S)
            requires_m = re.search(r"requires=\[(.*?)\]", block, re.S)
            targets_m = re.search(r"targets=\[(.*?)\]", block, re.S)
            plugins[appid] = {
                "entry": entry_m.group(1) if entry_m else None,
                "sources": (
                    re.findall(r'"([^"]+)"', sources_m.group(1)) if sources_m else []
                ),
                "requires": (
                    re.findall(r'"([^"]+)"', requires_m.group(1)) if requires_m else []
                ),
                "targets": (
                    re.findall(r'"([^"]+)"', targets_m.group(1)) if targets_m else []
                ),
                "type_plugin": "FlipperAppType.PLUGIN" in block,
                "embedded": "fal_embedded=True" in block,
            }
    return gui_app, plugins


def main():
    styles = parse_enum()
    table = parse_table()
    gui_app, fam_plugins = parse_fam()

    if not styles:
        fail("no MenuStyle entries parsed")
    if gui_app is None:
        fail("gui App() not found in application.fam")
    else:
        if "!menu_styles" not in gui_app["sources"]:
            fail("gui App() sources must exclude '!menu_styles'")
        if any("menu_style_plugin.h" in h for h in gui_app["sdk_headers"]):
            fail("menu_style_plugin.h must NOT be in gui sdk_headers")

    if "MenuStyleList" not in table or table["MenuStyleList"] is not None:
        fail("MenuStyleList must stay resident (table entry must be NULL)")

    extra_table = set(table) - set(styles)
    if extra_table:
        fail(f"unknown MenuStyle entries in menu.c table: {sorted(extra_table)}")

    seen_plugins = {}
    for style in styles:
        if style not in table:
            fail(f"{style}: missing from menu_style_plugin_names in menu.c")
            continue
        plugin_id = table[style]
        if style == "MenuStyleList":
            continue
        if not plugin_id:
            fail(f"{style}: expected plugin name, got NULL")
            continue
        if plugin_id in seen_plugins:
            fail(
                f"duplicate plugin id {plugin_id} for {seen_plugins[plugin_id]} and {style}"
            )
        seen_plugins[plugin_id] = style

        app = fam_plugins.get(plugin_id)
        if not app:
            fail(f'{style}: missing App(appid="{plugin_id}") in application.fam')
            continue
        if not app["type_plugin"]:
            fail(f"{plugin_id}: apptype must be FlipperAppType.PLUGIN")
        if app["embedded"]:
            fail(f"{plugin_id}: must not set fal_embedded=True (must deploy to SD)")
        if app["requires"] != ["gui"]:
            fail(f"{plugin_id}: requires must be ['gui'], got {app['requires']}")
        if "f7" not in app["targets"]:
            fail(f"{plugin_id}: targets must include 'f7'")
        expected_src = f"modules/menu_styles/{plugin_id}.c"
        if app["sources"] != [expected_src]:
            fail(
                f"{plugin_id}: sources must be [{expected_src!r}], got {app['sources']}"
            )

        src_path = GUI_DIR / expected_src
        if not src_path.is_file():
            fail(f"{plugin_id}: missing source file {src_path}")
            continue
        src_text = src_path.read_text()
        entry = app["entry"]
        if not entry or not re.search(
            rf"\b{re.escape(entry)}\s*\(\s*void\s*\)", src_text
        ):
            fail(f"{plugin_id}: entry_point {entry!r} not defined in {expected_src}")
        if (
            "MENU_STYLE_PLUGIN_APP_ID" not in src_text
            or "MENU_STYLE_PLUGIN_API_VERSION" not in src_text
        ):
            fail(
                f"{plugin_id}: descriptor must use MENU_STYLE_PLUGIN_APP_ID and MENU_STYLE_PLUGIN_API_VERSION"
            )

    if PLUGIN_DIR.is_dir():
        disk_sources = sorted(p.stem for p in PLUGIN_DIR.glob("*.c"))
        for stem in disk_sources:
            if stem not in seen_plugins:
                fail(
                    f"orphan plugin source modules/menu_styles/{stem}.c not in menu.c table"
                )
    else:
        fail(f"missing directory {PLUGIN_DIR}")

    extra_fam = set(fam_plugins) - set(seen_plugins)
    if extra_fam:
        fail(
            f"extra menu_style_* apps in application.fam not in menu.c table: {sorted(extra_fam)}"
        )

    if errors:
        for message in errors:
            print("FAIL:", message)
        return 1
    print(f"ok: {len(styles)} styles (1 resident + {len(seen_plugins)} plugins)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
