#!/usr/bin/env python3
"""Headless FlipperEmu check: does Sub-GHz Read decode the remotes it should?

The unit tests decode the same captures, but with no app around them. The app
filters signals and takes them from the radio while the screen, the SD card
and the other decoders are busy too. This boots the firmware, opens Sub-GHz >
Read on a few bands and modulations, puts the unit tests' raw captures on the
air one after the other, and looks for the protocol's name in the firmware's
log.

  FLIPPEREMU_HOME=... scripts/subghz_read_check.py flipper-z-f7-update-*.tgz
"""

import argparse
import os
import pathlib
import re
import shutil
import sys
import time

REPO = pathlib.Path(__file__).resolve().parents[1]
CAPTURES = REPO / "applications/debug/unit_tests/resources/unit_tests/subghz"
EMU_HOME = pathlib.Path(
    os.environ.get(
        "FLIPPEREMU_HOME", "/Users/calvingunther/Developer/FlipDev/FlipperEmu"
    )
)
sys.path.insert(0, str(EMU_HOME / "scripts"))

from files_check import Bench, CRASH  # noqa: E402
from fe_cli import FlipperCli, usb_endpoint  # noqa: E402
from fe_files import CliFiles  # noqa: E402
from fe_monitor import Monitor  # noqa: E402
import check_limit  # noqa: E402

SETTINGS = "/ext/subghz/assets/last_subghz.settings"

# Capture (without _raw.sub) and the protocol it has to be decoded as
FIRMWARE_433 = {
    "doorhan": "KeeLoq",
    "nice_flor_s": "Nice FloR-S",
    "security_pls_2_0": "Security+ 2.0",
    "somfy_telis": "Somfy Telis",
}
REMOTES_433 = {
    "princeton": "Princeton",
    "holtek": "Holtek",
    "nice_flo": "Nice FLO",
    "came": "CAME",
    "gate_tx": "GateTX",
    "smc5326": "SMC5326",
    "intertechno_v3": "Intertechno_V3",
    "dooya": "Dooya",
    "came_twee": "CAME TWEE",
    "nero_sketch": "Nero Sketch",
    "nero_radio": "Nero Radio",
    "ido_117_111": "iDo 117/111",
    "hormann_hsm": "Hormann HSM",
    "bett": "BETT",
    "doitrand": "Doitrand",
    "power_smart": "Power Smart",
    "clemsa": "Clemsa",
    "holtek_ht12x": "Holtek_HT12X",
}
MORE_REMOTES_433 = {
    "mastercode": "Mastercode",
    "legrand": "Legrand",
    "dickert": "Dickert_MAHS",
    "gangqi": "GangQi",
    "marantec24": "Marantec24",
    "hollarm": "Hollarm",
    "hay21": "Hay21",
    "revers_rb2": "Revers_RB2",
    "magellan": "Magellan",
    "feron": "Feron",
    "roger": "Roger",
}
REMOTES_315 = {
    "princeton": "Princeton",
    "holtek": "Holtek",
    "came": "CAME",
    "honeywell_wdb": "Honeywell",
    "linear": "Linear",
    "linear_delta3": "LinearDelta3",
    "megacode": "MegaCode",
}
WEATHER = {
    "bresser_3ch": "Bresser-3CH",
    "solight_te44": "Solight TE44",
    "vauno_en8822c": "Vauno-EN8822C",
}
FM_868 = {
    "hormann_bisecur_1C84A55B": "Hormann BiSecur",
}
FM_433 = {
    "ansonic": "Ansonic",
}

# Name, frequency, preset index, captures that must decode
SESSIONS = (
    (
        "AM650 433.92",
        433920000,
        1,
        {**FIRMWARE_433, **REMOTES_433, **MORE_REMOTES_433, **WEATHER},
    ),
    ("AM650 315.00", 315000000, 1, REMOTES_315),
    ("FM238 868.35", 868350000, 2, FM_868),
    ("FM238 433.92", 433920000, 2, FM_433),
)

# A capture is played in pieces of this many durations until it is decoded
PIECE = 1200
LONGEST = 6000


def raw_durations(path):
    out = []
    for line in re.findall(r"^RAW_Data:(.*)$", path.read_text(), re.M):
        out += [int(v) for v in re.findall(r"-?\d+", line)]
    return [v for v in out if v]


def load_capture(name):
    return raw_durations(CAPTURES / f"{name}_raw.sub")[:LONGEST]


class Session:
    def __init__(self, bench, mon, cli):
        self.bench, self.mon, self.cli = bench, mon, cli

    def free_heap(self):
        found = re.search(r"Free heap size:\s*(\d+)", self.cli.run("free", timeout=20))
        return int(found.group(1)) if found else None

    def running(self):
        return 'application "' in self.cli.run("loader info", timeout=15).lower()

    def close(self):
        self.cli.run("loader close", timeout=15)
        end = time.time() + 20
        while time.time() < end and self.running():
            self.mon.press("back")
            time.sleep(0.3)

    def set_tuning(self, frequency, preset):
        text = (
            "Filetype: Flipper SubGhz Last Setting File\nVersion: 3\n"
            f"Frequency: {frequency}\nPreset: {preset}\nDelOldSignals: true\n"
        )
        CliFiles(self.cli).write(SETTINGS, text.encode())

    def open_read(self):
        self.cli.run('loader open "Sub-GHz"', timeout=20)
        end = time.time() + 20
        while time.time() < end and not self.running():
            time.sleep(0.2)
        time.sleep(1.0)
        self.mon.press("ok")
        time.sleep(2.0)

    def decodes(self, name, protocol, frequency):
        """Play a capture; the seconds until the app received the protocol, or None"""
        log = self.bench.uart
        mark = log.stat().st_size
        durations = load_capture(name)
        air = self.bench.dir / "air.txt"
        wanted = f"Received {protocol}".encode()
        started = time.time()

        def received():
            with open(log, "rb") as f:
                f.seek(mark)
                for line in f.read().splitlines():
                    if line.rstrip().endswith(wanted):
                        return True
            return False

        # Pieces overlap, so a signal across the end of one is whole in the next
        for start in range(0, len(durations), PIECE * 2 // 3):
            air.write_text(
                f"@{frequency} "
                + " ".join(map(str, durations[start : start + PIECE]))
                + " -60000"
            )
            self.mon.cmd(f"qom-set /machine/subghz rx file:{air}")
            end = time.time() + 20
            while time.time() < end:
                if received():
                    return time.time() - started
                if "busy" not in self.mon.cmd("qom-get /machine/subghz rx"):
                    break
                time.sleep(0.05)
            time.sleep(0.15)
            if received():
                return time.time() - started
        return None

    def send_selected(self):
        """Open the selected capture, hold OK, go back. The durations sent"""
        folder = self.bench.dir / "subghz-tx"
        before = set(folder.glob("*")) if folder.exists() else set()
        self.mon.press("ok")  # Signal Info
        time.sleep(1.0)
        self.mon.press("ok", 700)  # Send
        time.sleep(2.0)
        self.mon.press("back")
        time.sleep(2.0)
        new = set(folder.glob("*")) - before if folder.exists() else set()
        return [v for f in new for v in raw_durations(f)]

    def receive_away_from_list(
        self, frequency, key, hold, back, names=("princeton", "holtek", "came")
    ):
        """Leave Read's list with a key, receive, and come back. Did it all work?"""
        self.mon.press(key, hold)
        time.sleep(1.5)
        for name in names:
            if self.decodes(name, REMOTES_433[name], frequency) is None:
                return False
        self.mon.press(back)
        time.sleep(3.0)
        return self.running()

    def hold_back(self, frequency, names=("princeton", "holtek", "came")):
        """Holding Back in Read asks about the signals: stay and receive, then leave"""
        self.mon.press("back", 900)
        time.sleep(1.5)
        self.mon.press("right")  # Stay
        time.sleep(3.0)
        for name in names:
            if self.decodes(name, REMOTES_433[name], frequency) is None:
                return False
        self.mon.press("back", 900)
        time.sleep(1.5)
        self.mon.press("left")  # Continue, to the menu
        time.sleep(1.5)
        self.mon.press("ok")  # Read, with an empty list
        time.sleep(3.0)
        return self.running()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("firmware", help="flipper-z-f7-update-*.tgz")
    ap.add_argument("--timeout", type=float, default=180.0, help="boot timeout, s")
    ap.add_argument("--only", help="run the sessions whose name contains this")
    ap.add_argument("--keep", action="store_true", help="keep the emulated device")
    args = ap.parse_args()
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(line_buffering=True)

    check_limit.arm(600)
    bench = Bench(
        f"subghzread-{os.getpid()}",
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
        session = Session(bench, mon, cli)

        for name, frequency, preset, captures in SESSIONS:
            if args.only and args.only not in name:
                continue
            print(f"{name}:")
            session.set_tuning(frequency, preset)
            mark = bench.uart.stat().st_size
            session.open_read()
            print(f"  [RAM] Read: {session.free_heap()} bytes of heap free")
            if name == SESSIONS[0][0]:
                # Sending stops the receiver, which has to work again after it
                decoded = session.decodes("came", "CAME", frequency)
                sent = session.send_selected()
                again = session.decodes("nice_flo", "Nice FLO", frequency)
                check("receive, send that, receive again", decoded and sent and again)

                # The list is freed when Read leaves the screen, but signals keep
                # coming. The last in the list was a Nice FLO (700 us), and the
                # last that came while a signal was open is a CAME (320 us).
                ok = session.receive_away_from_list(frequency, "ok", 100, "back")
                if check("receive while a signal is open", ok):
                    for _ in range(12):
                        mon.press("down")
                    time.sleep(0.5)
                    sent = session.send_selected()
                    shortest = min(map(abs, sent), default=0)
                    ok = check(
                        "... and they are in the list after",
                        0 < shortest < 600,
                        f"shortest pulse {shortest} us",
                    )
                ok = ok and check(
                    "receive while the settings are open",
                    session.receive_away_from_list(frequency, "left", 100, "back"),
                )
                ok = ok and check(
                    "hold Back in Read: stay and receive, then discard",
                    session.hold_back(frequency),
                )
                if not ok:
                    print(bench.uart_text(every=True)[-3000:])
                    return 1
            missed = []
            for capture, protocol in captures.items():
                if session.decodes(capture, protocol, frequency) is None:
                    missed.append(protocol)
            check(
                f"{name}: {len(captures)} remotes decode",
                not missed,
                f"missed {', '.join(missed)}" if missed else "",
            )
            print(f"  [RAM] after: {session.free_heap()} bytes of heap free")
            if name == SESSIONS[0][0]:
                # The list is full now. The history must not grow into the memory
                # that the list needs when it comes back.
                ok = session.receive_away_from_list(
                    frequency, "ok", 100, "back", REMOTES_433
                )
                check(
                    f"{len(REMOTES_433)} signals while one of a full list is open", ok
                )
                print(f"  [RAM] back: {session.free_heap()} bytes of heap free")
            session.close()
            with open(bench.uart, "rb") as f:
                f.seek(mark)
                for line in f.read().decode(errors="replace").splitlines():
                    if "SubGhzPlugins" in line:
                        print("   ", re.sub(r"\x1b\[[0-9;]*m", "", line))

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
