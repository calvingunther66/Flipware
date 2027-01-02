#!/usr/bin/env python3
"""Check the module slots: libraries that are programmed into flash when an app needs them
(documentation/ModuleSlots.md).

    slots_check.py flipper-z-f7-update-*.tgz    (in FlipperEmu's folder)

Boots a throwaway device and opens the apps that use the slots. Then it does to the flash
and the SD card what a power loss, a bad card and years of use would do. Every time the
firmware has to start, an app that can't have its library has to say why, and the next
good load has to repair it. Exit status 0 = pass.
"""

import argparse
import concurrent.futures
import os
import pathlib
import re
import shutil
import struct
import subprocess
import sys
import time
import zlib

sys.path.insert(0, str(pathlib.Path("scripts").resolve()))
import check_limit
from files_check import CRASH, Bench, check, results

FLASH = 0x08000000
# targets/f7/furi_hal/furi_hal_flash_i.h
MAIN_SLOT = 0x080A7000 - FLASH
SMALL_SLOT = 0x080CC000 - FLASH
JOURNAL = 0x080D6000 - FLASH
PAGE = 4096
MAGIC = b"FLSL"
JOURNAL_MAGIC = b"FLLSWR01"
SLOT_FILES = "/ext/apps_data/slots"

NFC = "NFC"
RFID = "125 kHz RFID"
SUBGHZ = "Sub-GHz"


def wear_record(*loads):
    """ModuleSlotWear in module_slot_i.h"""
    data = struct.pack("<3H", *loads)
    return data + struct.pack("<H", (zlib.crc32(data) & 0xFFFF) ^ 0x5A17)


class Slots(Bench):
    def flash(self, offset, size):
        with open(self.dir / "flash.img", "rb") as f:
            f.seek(offset)
            return f.read(size)

    def set_flash(self, offset, data):
        """Only while the device is stopped"""
        with open(self.dir / "flash.img", "r+b") as f:
            f.seek(offset)
            f.write(data)

    def cli(self, command):
        return self.fe("cli", command, timeout=60)[1]

    def loads(self, name):
        """How often this run programmed a library"""
        return len(re.findall(rf"Loaded {re.escape(name)} \(", self.uart_text()))

    def journal(self):
        """Loads of (RFID, NFC, Sub-GHz) as the journal has them"""
        page = self.flash(JOURNAL, PAGE)
        best = (0, 0, 0)
        if page[:8] == JOURNAL_MAGIC:
            for i in range(8, PAGE, 8):
                loads = struct.unpack("<3H", page[i : i + 6])
                if page[i : i + 8] == wear_record(*loads) and sum(loads) >= sum(best):
                    best = loads
        return best

    def open(self, app, close=True):
        """Open an app: (it runs, what the CLI said)"""
        said = self.cli(f'loader open "{app}"').strip()
        time.sleep(1)
        info = self.cli("loader info").strip()
        runs = "is running" in info and "No application" not in info
        if runs and close:
            self.cli("loader close")
            time.sleep(1)
        return runs, f"{said}\n{info}"

    def boot(self):
        ok = self.start()
        code, text = self.fe("wait", "--timeout", self.timeout)
        ok = ok and code == 0
        return check("the firmware starts", ok, text + self.uart_text()[-1500:])

    def kill(self):
        """Take the power away: the emulator gets no chance to finish anything"""
        subprocess.run(["pkill", "-KILL", "-f", f"qemu-system-arm.*{self.name}"])
        self.proc.wait(timeout=20)
        self.log.close()
        self.proc = None


def normal_use(b, work):
    runs, said = b.open(NFC)
    check("NFC opens, after its library was loaded", runs and b.loads(NFC) == 1, said)
    runs, said = b.open(RFID)
    check("RFID opens, after its library was loaded", runs and b.loads(RFID) == 1, said)
    runs, said = b.open(NFC)
    check("NFC opens again and nothing is loaded", runs and b.loads(NFC) == 1, said)
    check("the journal counted both loads", b.journal() == (1, 1, 0), b.journal())
    for slot, name in ((MAIN_SLOT, NFC), (SMALL_SLOT, RFID)):
        check(f"the slot has {name}", b.flash(slot, 4) == MAGIC)
    line = re.search(r"Loaded NFC .*", b.uart_text())
    print(f"      {line.group(0) if line else 'no load time in the log'}")


def swaps(b, work):
    """NFC and Sub-GHz share the main slot"""
    b.open(NFC, close=False)
    said = b.cli("subghz rx_carrier 433920000")
    check(
        "NFC is open: the subghz command is refused and says why",
        "Library In Use" in said and b.loads(SUBGHZ) == 0,
        said,
    )
    info = b.cli("loader info")
    check("NFC still runs", "is running" in info, info)
    b.cli("loader close")
    time.sleep(1)
    runs, said = b.open(SUBGHZ)
    check("Sub-GHz opens in the place of NFC", runs and b.loads(SUBGHZ) == 1, said)
    runs, said = b.open(RFID)
    check("RFID opens and nothing is loaded", runs and b.loads(RFID) == 1, said)
    runs, said = b.open(NFC)
    check("NFC opens in the place of Sub-GHz", runs and b.loads(NFC) == 2, said)
    check("the journal counted every load", b.journal() == (1, 2, 1), b.journal())


def damaged_flash(b, work):
    b.stop()
    at = MAIN_SLOT + 50_000
    b.set_flash(at, bytes([b.flash(at, 1)[0] ^ 0x10]))
    if b.boot():
        runs, said = b.open(NFC)
        check(
            "a flipped bit in flash: the library is loaded again, NFC opens",
            runs and b.loads(NFC) == 1,
            said,
        )
        runs, said = b.open(RFID)
        check("the other slot was left alone", runs and b.loads(RFID) == 0, said)


def damaged_card(b, work):
    good = work / "nfc.slot"
    b.fe("pull", f"{SLOT_FILES}/nfc.slot", good)
    bad = bytearray(good.read_bytes())
    bad[len(bad) // 2] ^= 1
    (work / "bad").mkdir()
    (work / "bad/nfc.slot").write_bytes(bad)

    b.fe("rm", f"{SLOT_FILES}/nfc.slot")
    b.stop()
    if not b.boot():
        return
    runs, said = b.open(NFC)
    check("no library on the card: NFC opens from the copy in flash", runs, said)

    b.stop()
    b.set_flash(MAIN_SLOT, b"\xff" * PAGE)
    if not b.boot():
        return
    runs, said = b.open(NFC)
    check(
        "no library on the card or in flash: NFC does not open and says why",
        not runs and "Check the SD card" in said,
        said,
    )

    b.fe("push", work / "bad/nfc.slot", SLOT_FILES)
    runs, said = b.open(NFC)
    check(
        "a damaged library on the card: NFC does not open and says why",
        not runs and "Reinstall the firmware" in said,
        said,
    )
    check("nothing was written to the slot", b.flash(MAIN_SLOT, 8) == b"\xff" * 8)
    runs, said = b.open(RFID)
    check("RFID still opens", runs, said)

    b.fe("rm", f"{SLOT_FILES}/nfc.slot")
    b.fe("push", good, SLOT_FILES)
    runs, said = b.open(NFC)
    check("the good file is back: NFC opens without a reboot", runs, said)


def power_loss(b, work):
    """Kill the emulator while it programs the slot"""
    before = b.journal()
    for _ in range(6):
        b.stop()
        b.set_flash(MAIN_SLOT + PAGE, b"\x00" * 8)  # the library has to be loaded
        if not b.boot():
            return
        opening = b.bg("cli", f'loader open "{NFC}"')
        end = time.time() + 20
        while time.time() < end and b.flash(MAIN_SLOT, 4) == MAGIC:
            pass
        b.kill()
        opening.kill()
        opening.wait()
        if b.flash(MAIN_SLOT, 4) != MAGIC:
            break
    else:
        check("the power went away in the middle of a load", False)
        return
    blank = b.flash(MAIN_SLOT, SMALL_SLOT - MAIN_SLOT).count(b"\xff" * 64)
    check(
        "the power went away in the middle of a load: the slot counts as empty",
        True,
        f"{blank} blank blocks",
    )
    if b.boot():
        runs, said = b.open(NFC)
        check(
            "NFC opens, after its library was loaded again",
            runs and b.loads(NFC) == 1,
            said,
        )
        after = b.journal()
        check(
            "the journal did not lose count",
            sum(after) > sum(before),
            f"{before} -> {after}",
        )


def worn_out(b, work):
    b.stop()
    b.set_flash(
        JOURNAL, JOURNAL_MAGIC + wear_record(3, 6000, 4000) + b"\xff" * (PAGE - 16)
    )
    if not b.boot():
        return
    runs, said = b.open(NFC)
    check("at the wear limit: the library that is there keeps working", runs, said)
    b.stop()
    b.set_flash(MAIN_SLOT, b"\xff" * PAGE)
    if not b.boot():
        return
    runs, said = b.open(NFC)
    check(
        "at the wear limit: no more loads, and it says why",
        not runs and "ModuleSlots.md" in said and b.flash(MAIN_SLOT, 4) != MAGIC,
        said,
    )
    (work / "ignore_wear").write_text("")
    b.fe("push", work / "ignore_wear", SLOT_FILES)
    runs, said = b.open(NFC)
    check(
        "with the ignore_wear file it loads anyway",
        runs and b.journal() == (3, 6001, 4000),
        f"{said} {b.journal()}",
    )


def run_part(args, number, steps):
    b = Slots(f"slt{number}-{os.getpid()}", args.firmware, args.timeout)
    work = b.dir.parent / f"{b.name}-files"
    work.mkdir(parents=True)
    try:
        ok = b.start(first=True)
        code, text = b.fe("wait", "--timeout", args.timeout) if ok else (1, "")
        if not check(
            f"device {number}: the firmware starts for the first time",
            ok and code == 0,
            text + b.uart_text()[-2000:],
        ):
            return
        for step in steps:
            step(b, work)
        check(
            f"device {number}: no crash in the firmware's log",
            not CRASH.search(b.uart_text(every=True)),
        )
    except Exception as e:  # noqa: BLE001
        check(f"device {number}: the check ran to its end", False, repr(e))
    finally:
        b.stop()
        shutil.rmtree(work, ignore_errors=True)
        if not args.keep:
            shutil.rmtree(b.dir, ignore_errors=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("firmware")
    parser.add_argument("--timeout", type=float, default=120.0)
    parser.add_argument("--keep", action="store_true", help="keep the throwaway device")
    args = parser.parse_args()
    check_limit.arm(600)

    # Two devices at the same time, so that the reboots don't add up
    parts = (
        (normal_use, swaps, damaged_flash, damaged_card),
        (normal_use, power_loss, worn_out),
    )
    with concurrent.futures.ThreadPoolExecutor() as pool:
        list(pool.map(lambda i: run_part(args, i, parts[i]), range(len(parts))))
    failed = [label for label, ok in results if not ok]
    print(f"{len(results) - len(failed)} of {len(results)} passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
