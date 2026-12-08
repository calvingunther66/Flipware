#!/usr/bin/env python3
"""FlipperEmu check for the CLI `screen` command (documentation/AsciiScreen.md).

    FLIPPEREMU_HOME=~/FlipperEmu scripts/emu_screen_check.py flipper-z-f7-update-*.tgz

Boots a throwaway device, runs `screen`, and checks the picture is 32 rows of
128 half-block cells and that `input send ok short` changes it, and that the device did not reboot on the way.
Exit status 0 = pass.
"""
import os
import pathlib
import subprocess
import sys
import time

ROOT = pathlib.Path(os.environ.get("FLIPPEREMU_HOME", "/opt/flipperemu"))
NAME = "screen-check"
EMU = [sys.executable, str(ROOT / "flipperemu"), "-d", NAME]


def fe(*a, timeout=120):
    r = subprocess.run(
        EMU + list(a),
        capture_output=True,
        text=True,
        timeout=timeout,
        stdin=subprocess.DEVNULL,
        cwd=ROOT,
    )
    return r.stdout


def picture(out):
    # The launcher strips trailing blanks, so pad each row back to 128 cells.
    lines = out.splitlines()[:32]
    if len(lines) == 32 and not set(lines[31]) <= set(" ▀▄█"):
        lines[31] = ""  # an all-blank last row is stripped altogether
    rows = [l.ljust(128) for l in lines]
    if len(rows) != 32 or any(len(l) != 128 or not set(l) <= set(" ▀▄█") for l in rows):
        return []
    return rows


def frame():
    for _ in range(4):  # the first CLI call after boot can come back empty
        out = fe("cli", "screen")
        rows = picture(out)
        if rows:
            return rows
        time.sleep(2)
    return []


def main():
    fw = str(pathlib.Path(sys.argv[1]).resolve())
    uart = ROOT / "devices" / NAME / "uart.log"
    (ROOT / "devices" / NAME).mkdir(parents=True, exist_ok=True)
    proc = subprocess.Popen(
        EMU
        + [
            "run",
            "--headless",
            "--audio",
            "none",
            "--serial",
            f"file:{uart}",
            "-f",
            fw,
        ],
        cwd=ROOT,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.STDOUT,
    )
    try:
        end = time.time() + 300
        while time.time() < end and "Startup complete" not in (
            uart.read_text(errors="replace") if uart.exists() else ""
        ):
            time.sleep(0.5)
        time.sleep(8)
        a = frame()
        ok = len(a) == 32
        print("screen: %d rows" % len(a), "PASS" if ok else "FAIL")
        fe("cli", "input send ok short")
        time.sleep(1)
        b = frame()
        changed = len(b) == 32 and a != b
        print("ok press changes the picture:", "PASS" if changed else "FAIL")
        bad = "sage" in fe("cli", "screen nope")
        print("bad argument rejected:", "PASS" if bad else "FAIL")
        # A crash in the command still prints the frame first, so count the boots
        alive = uart.read_text(errors="replace").count("Startup complete") == 1
        print("no reboot:", "PASS" if alive else "FAIL")
        return 0 if ok and changed and bad and alive else 1
    finally:
        fe("stop", timeout=30)
        proc.wait(timeout=30)


sys.exit(main())
