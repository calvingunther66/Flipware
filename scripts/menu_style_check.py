#!/usr/bin/env python3
"""Headless FlipperEmu check: does every main-menu style load from the SD card?

Picks each style in the Flipware app like a user would, opens the main menu and
looks at the screen: the style has to draw something of its own, react to the
arrow keys and open an app on OK. Then it takes one style's plugin off the card
and checks that the menu falls back to List.

  FLIPPEREMU_HOME=... scripts/menu_style_check.py flipper-z-f7-update-*.tgz
"""

import argparse
import os
import pathlib
import re
import shutil
import sys
import time

from PIL import Image

REPO = pathlib.Path(__file__).resolve().parents[1]
SCENE = (
    REPO
    / "applications/main/momentum_app/scenes/momentum_app_scene_interface_mainmenu.c"
)
MENU = REPO / "applications/services/gui/modules/menu.c"
EMU_HOME = pathlib.Path(
    os.environ.get(
        "FLIPPEREMU_HOME", "/Users/calvingunther/Developer/FlipDev/FlipperEmu"
    )
)
sys.path.insert(0, str(EMU_HOME / "scripts"))

from files_check import Bench, CRASH  # noqa: E402
from fe_cli import FlipperCli, usb_endpoint  # noqa: E402
from fe_monitor import Monitor  # noqa: E402
import check_limit  # noqa: E402

# The styles that go to a near item with Right. The others do with Down, and Right can take them as
# far as Bad KB, which takes the USB port away from this check
HORIZONTAL = ("Wii", "DSi", "PS4", "Vertical", "CoverFlow", "Grid", "Macintosh", "3D")
PLUGINS = "/ext/apps_data/gui/plugins"


# The selected icon can be animated, so the same menu can differ by about this many pixels
SAME = 100


def differ(one, other):
    return sum(a != b for a, b in zip(one, other)) > SAME


def styles():
    """[(name in the settings, plugin or None)], in the order of the setting"""
    names = re.search(
        r"menu_style_names\[MenuStyleCount\] = \{(.*?)\};", SCENE.read_text(), re.S
    )
    table = re.search(
        r"menu_style_plugin_names\[MenuStyleCount\] = \{(.*?)\};",
        MENU.read_text(),
        re.S,
    )
    names = re.findall(r'"([^"]+)"', names.group(1))
    plugins = re.findall(r'= (?:NULL|"([^"]+)")', table.group(1))
    if len(names) != len(plugins):
        sys.exit(f"{len(names)} style names, but {len(plugins)} plugin table entries")
    return list(zip(names, [plugin or None for plugin in plugins]))


class Ui:
    def __init__(self, bench, mon, cli, shots):
        self.bench, self.mon, self.cli, self.shots = bench, mon, cli, shots

    def app(self):
        found = re.search(
            r'application "([^"]+)"', self.cli.run("loader info", timeout=15), re.I
        )
        return found.group(1) if found else None

    def wait_app(self, running, seconds=20):
        end = time.time() + seconds
        while time.time() < end:
            if bool(self.app()) == running:
                return True
            time.sleep(0.1)
        return False

    def press(self, *keys):
        for key in keys:
            self.mon.press(key)
            time.sleep(0.12)

    def screen(self, name):
        """The screen's 128x64 pixels"""
        path = self.shots / f"{name}.png"
        self.mon.screenshot(str(path))
        with Image.open(path) as image:
            image = image.convert("L")
            scale = (image.width - 32) // 128
            return [
                image.getpixel((17 + x * scale, 17 + y * scale)) > 60
                for y in range(64)
                for x in range(128)
            ]

    def next_style(self):
        """Flipware > Interface > Mainmenu > Menu Style, one to the right"""
        self.cli.run('loader open "Flipware"', timeout=20)
        self.wait_app(True)
        time.sleep(0.7)
        self.press("ok", "down", "ok", "right", "back", "back", "back")
        return self.wait_app(False)

    def open_menu(self):
        self.press("ok")
        time.sleep(0.8)

    def log_since(self, mark):
        with open(self.bench.uart, "rb") as f:
            f.seek(mark)
            return f.read().decode(errors="replace")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("firmware", help="flipper-z-f7-update-*.tgz")
    ap.add_argument("--timeout", type=float, default=180.0, help="boot timeout, s")
    ap.add_argument("--keep", action="store_true", help="keep the emulated device")
    args = ap.parse_args()
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(line_buffering=True)

    check_limit.arm(600)
    bench = Bench(
        f"menustyles-{os.getpid()}",
        str(pathlib.Path(args.firmware).resolve()),
        args.timeout,
    )
    failed = []
    mon = cli = None

    def check(label, ok, detail=""):
        print(
            f"  {'PASS' if ok else 'FAIL'}  {label}{f' ({detail})' if detail else ''}"
        )
        if not ok:
            failed.append(label)
        return ok

    try:
        if not check("boot", bench.start(first=True)):
            return 1
        bench.fe("wait", "--timeout", args.timeout)
        mon = Monitor(str(bench.dir / "monitor.sock"))
        cli = FlipperCli(usb_endpoint(mon))
        cli.read_until_prompt(15)
        mon.press("back")
        time.sleep(0.5)
        shots = bench.dir / "menu-styles"
        shots.mkdir(exist_ok=True)
        ui = Ui(bench, mon, cli, shots)

        table = styles()
        settings = "/int/.momentum_settings.txt"
        found = re.search(r"menu_style: (\d+)", cli.run(f"storage read {settings}"))
        current = int(found.group(1)) if found else [n for n, _ in table].index("DSi")

        # To the end of the setting, then one step at a time: it does not wrap around
        seen = []
        cli.run('loader open "Flipware"', timeout=20)
        ui.wait_app(True)
        time.sleep(0.7)
        ui.press("ok", "down", "ok", *["left"] * current, "back", "back", "back")
        ui.wait_app(False)

        for number, (name, plugin) in enumerate(table):
            if number:
                ui.next_style()
            mark = bench.uart.stat().st_size
            ui.open_menu()
            first = ui.screen(f"{number:02}-{name}")
            ui.press("right" if name in HORIZONTAL else "down")
            time.sleep(0.2)
            moved = ui.screen(f"{number:02}-{name}-next")
            ui.press("ok")
            opened = ui.wait_app(True, 10)
            app = ui.app()
            cli.run("loader close", timeout=15)
            ui.wait_app(False)
            ui.press("back", *([] if opened else ["back", "back"]))
            log = ui.log_since(mark)
            problems = []
            if "Failed to load menu style" in log:
                problems.append("plugin did not load")
            for other, picture in seen:
                if not differ(first, picture):
                    problems.append(f"looks like {other}")
            if not differ(first, moved):
                problems.append("arrow key changes nothing")
            if not opened:
                problems.append("OK opens nothing")
            seen.append((name, first))
            check(name, not problems, ", ".join(problems) or f"OK opened {app}")

        # A card without the plugin of the style in use
        _, last_plugin = table[-1]

        cli.run(f"storage rename {PLUGINS}/{last_plugin}.fal {PLUGINS}/away.fal")
        mark = bench.uart.stat().st_size
        ui.open_menu()
        picture = ui.screen("fallback")
        ui.press("back")
        check(
            f"List without {last_plugin}.fal on the card",
            not differ(picture, seen[0][1])
            and "Failed to load menu style" in ui.log_since(mark),
        )

        log = bench.uart_text(every=True)
        check("no crash", not CRASH.search(log))
        check("one boot", log.count("Startup complete") == 1)
    finally:
        if cli is not None:
            cli.close()
        if mon is not None:
            try:
                mon.cmd("quit")
            except OSError:
                pass
            mon.close()
        bench.stop()
        if not args.keep:
            shutil.rmtree(bench.dir, ignore_errors=True)

    print(f"{len(failed)} failed" if failed else "all passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
