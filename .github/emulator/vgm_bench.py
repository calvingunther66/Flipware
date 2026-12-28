#!/usr/bin/env python3
"""Check VGM Bench (applications/system/vgm_bench) in FlipperEmu.

    vgm_bench.py FIRMWARE.tgz          the check, exit status 0 = pass
    vgm_bench.py module -d DEV vgm ... FlipperEmu's `vgm`, with a bench
    vgm_bench.py --shots DIR FIRMWARE.tgz   also keep a picture of every screen
    vgm_bench.py --golden FIRMWARE.tgz      write the expected screens anew

The module is the version 2 module of vgm_v2.py with the jobs of
app/bench/bench_job.h in the VGM firmware. Its pins have signals on them, and
what its generator plays appears on the pins too, as if every output were
looked at by the analyzer: a UART on GPIO 16, I2C on 17 and 22, 1 kHz on 23 and
a sine wave on analog input 26.

Run it from FlipperEmu's folder, or set FLIPPEREMU_HOME.
"""

import itertools
import math
import os
import pathlib
import re
import runpy
import subprocess
import sys
import tempfile
import time

import vgm_v2

HERE = pathlib.Path(__file__).resolve().parent
ROOT = vgm_v2.ROOT
GOLDEN = HERE / "vgm_bench_screens"

TASK_BENCH = 8
OK, BAD_REQUEST, BUSY, BAD_RATE, NO_MEMORY, BAD_STATE = range(6)
IDLE, ARMED, RUNNING, DONE, FAILED = range(5)
CLOCK = 252_000_000
PINS = (16, 17, 22, 23, 26, 27, 28, 29, 21, 24, 25)


# ---- signals: lists of (seconds, level) that repeat after a time ----------


class Line:
    """What is on a pin"""

    def __init__(self, idle=0, steps=(), period=1.0):
        self.idle, self.steps, self.period = idle, list(steps), period

    def edges(self, start, end):
        """(time, level) of every step from start to end"""
        if not self.steps:
            return
        for turn in itertools.count(math.floor(start / self.period)):
            base = turn * self.period
            if base > end:
                return
            for at, level in self.steps:
                if start <= base + at <= end:
                    yield base + at, level

    def level(self, time):
        """The level just before a time"""
        level = self.steps[-1][1] if self.steps else self.idle
        for at, new in self.steps:
            if at < time % self.period:
                level = new
        return level


def uart(data, baud, bits=8, parity="N", stops=1, pause=0.0, inverted=False):
    levels = [1] * 2
    for byte in data:
        word = [(byte >> i) & 1 for i in range(bits)]
        check = [] if parity == "N" else [(sum(word) + (parity == "O")) & 1]
        levels += [0, *word, *check] + [1] * stops
    steps = [(i / baud, level ^ inverted) for i, level in enumerate(levels)]
    return Line(1, steps, len(levels) / baud + max(pause, 1e-9))


def two_lines(points, step, pause):
    """(clock, data) points -> two lines"""
    period = len(points) * step + max(pause, 1e-9)
    return [
        Line(1, [(i * step, point[line]) for i, point in enumerate(points)], period)
        for line in range(len(points[0]))
    ]


def i2c(address, data, rate, pause=0.0):
    points = [(1, 1), (1, 0), (0, 0)]
    for byte in [address << 1, *data]:
        for bit in [(byte >> i) & 1 for i in range(7, -1, -1)] + [0]:
            points += [(0, bit), (1, bit), (1, bit), (0, bit)]
    points += [(0, 0), (1, 0), (1, 1)]
    return two_lines(points, 1 / rate / 4, pause)


def spi(data, rate, mode, pause=0.0):
    """SCK, MOSI, CS"""
    idle, late = mode >> 1, mode & 1
    points = [(idle, 0, 1), (idle, 0, 0)]
    for byte in data:
        for bit in [(byte >> i) & 1 for i in range(7, -1, -1)]:
            if late:
                points += [(1 - idle, bit, 0), (1 - idle, bit, 0)]
                points += [(idle, bit, 0), (idle, bit, 0)]
            else:
                points += [(idle, bit, 0), (idle, bit, 0)]
                points += [(1 - idle, bit, 0), (1 - idle, bit, 0)]
    points += [(idle, 0, 0), (idle, 0, 1)]
    return two_lines(points, 1 / rate / 4, pause)


def pwm(frequency, duty):
    return Line(0, [(0, int(duty > 0)), (duty / frequency, 0)], 1 / frequency)


# ---- the module -----------------------------------------------------------


class Reader:
    def __init__(self, data):
        self.data, self.at = data, 0

    def get(self, size):
        if self.at + size > len(self.data):
            raise ValueError("the job is too short")
        self.at += size
        return int.from_bytes(self.data[self.at - size : self.at], "little")

    def rest(self):
        self.at, start = len(self.data), self.at
        return self.data[start:]


def run_bytes(value, count):
    if count < 32:
        return (value | count << 11).to_bytes(2, "little")
    out = bytearray(value.to_bytes(2, "little"))
    while count:
        out.append(count & 0x7F | (0x80 if count > 0x7F else 0))
        count >>= 7
    return bytes(out)


class BenchModel:
    """The jobs of the Bench. Only what a job asks for happens: time stands
    still in between, so that every run of the check sees the same."""

    def __init__(self, log):
        self.log = log
        self.lines = [Line() for _ in PINS]
        self.lines[0] = uart(b"Flipware!", 115200, pause=0.0005)
        self.lines[1], self.lines[2] = i2c(0x3C, b"\x00\xaf\x10", 100000, 0.0008)
        self.lines[3] = pwm(1000, 0.5)
        self.wired = list(self.lines)
        self.outputs = {}  # channel: line
        self.capture = None
        self.polls = 0
        self.scope = None

    def run(self, data):
        reader = Reader(data[1:])
        jobs = {
            0x00: self.info,
            0x01: self.start,
            0x02: self.status,
            0x03: self.stop,
            0x04: self.read,
            0x05: self.free,
            0x10: self.scope_start,
            0x11: self.scope_read,
            0x12: self.scope_stop,
            0x20: self.gen_pwm,
            0x22: self.gen_uart,
            0x23: self.gen_i2c,
            0x24: self.gen_spi,
            0x25: self.gen_replay,
            0x26: self.gen_stop,
            0x30: self.screen,
            0x31: self.screen_key,
        }
        job = jobs.get(data[0]) if data else None
        try:
            result = job(reader) if job else BAD_REQUEST
            if reader.at != len(reader.data):
                result = BAD_REQUEST
        except ValueError:
            result = BAD_REQUEST
        if isinstance(result, int):
            if result:
                self.log(f"bench: job {data[:1].hex()} refused: {result}")
            return bytes([result])
        return bytes([OK]) + result

    def info(self, _):
        return bytes([1, 11, 4, 0, 7]) + (126_000_000).to_bytes(4, "little") + b"\0"

    # The analyzer

    def start(self, r):
        channels, rate, samples, pre = r.get(2), r.get(4), r.get(4), r.get(4)
        mask, levels, rising, falling, either = (r.get(2) for _ in range(5))
        if not channels or not samples or pre > samples:
            return BAD_REQUEST
        real = CLOCK // max(2, round(CLOCK / rate))
        begin = 0.0101 + pre / real  # somewhere in the signals
        trigger = begin
        waits = mask | rising | falling | either
        if waits:
            trigger = self.find(begin, mask, levels, rising, falling, either)
        self.log(
            f"bench: capture {channels:#x} at {rate} for {samples}, {pre} before "
            f"{'the trigger' if waits else 'the start'}"
        )
        self.capture = {
            "rate": real,
            "never": trigger is None,
            "trigger": pre,
            "samples": samples,
            "channels": channels,
            "runs": [],
        }
        if trigger is not None:
            self.capture["runs"] = self.sample(channels, trigger, pre, samples, real)
        self.polls = 0
        return real.to_bytes(4, "little")

    def find(self, begin, mask, levels, rising, falling, either):
        found = []
        for channel, line in enumerate(self.lines):
            bit = 1 << channel
            if not (mask | rising | falling | either) & bit:
                continue
            if mask & bit and line.level(begin) == (levels >> channel & 1):
                found.append(begin)
            for at, level in line.edges(begin, begin + 3):
                if line.level(at) == level:
                    continue
                wanted = either | (rising if level else falling)
                if mask & bit and level == levels >> channel & 1:
                    wanted |= bit
                if wanted & bit:
                    found.append(at)
                    break
        return min(found, default=None)

    def sample(self, channels, trigger, pre, samples, rate):
        """Runs of (value, count); sample `pre` is the first at the trigger."""

        def number(time):
            return math.ceil((time - trigger) * rate - 1e-6) + pre

        start = trigger - pre / rate
        value = 0
        changes = {}
        for channel, line in enumerate(self.lines):
            if not channels >> channel & 1:
                continue
            value |= line.level(start) << channel
            for at, level in line.edges(start, start + samples / rate):
                changes.setdefault(number(at), []).append((channel, level))
        runs, since = [], 0
        for at in sorted(changes):
            new = value
            for channel, level in changes[at]:
                new = new & ~(1 << channel) | level << channel
            if new == value or at >= samples:
                continue
            if at > since:
                runs.append((value, at - since))
                since = at
            value = new
        runs.append((value, samples - since))
        return runs

    def status(self, _):
        c = self.capture
        if not c:
            return bytes(3 + 4 + 16)
        self.polls += 1
        state = ARMED if c["never"] else DONE if self.polls > 3 else RUNNING
        numbers = (c["rate"], 4), (c["samples"], 8), (c["trigger"], 8)
        return bytes([state, 0, 0]) + b"".join(
            n.to_bytes(size, "little") for n, size in numbers
        )

    def stop(self, _):
        if not self.capture:
            return BAD_STATE
        self.log("bench: capture stopped")
        if self.capture["never"]:
            self.capture.update(never=False, samples=0)
        return b""

    def read(self, r):
        part = r.get(2)
        if not self.capture:
            return BAD_STATE
        if part == 0:
            self.packed = [run_bytes(*run) for run in self.capture["runs"]]
        out = bytearray()
        while self.packed and len(out) + 7 < vgm_v2.MAX_PAYLOAD - 4:
            out += self.packed.pop(0)
        if not self.packed:
            self.log("bench: all read")
        return part.to_bytes(2, "little") + bytes([bool(self.packed)]) + out

    def free(self, _):
        self.capture = None
        return b""

    # The scope

    def scope_start(self, r):
        inputs, rate = r.get(1), r.get(4)
        if not 0 < inputs < 16 or rate * inputs.bit_count() > 500000:
            return BAD_RATE
        self.capture = None
        self.scope = [i for i in range(4) if inputs >> i & 1], rate
        self.log(f"bench: scope {inputs:#x} at {rate}")
        return rate.to_bytes(4, "little")

    def scope_read(self, r):
        source, falling, level = r.get(1), r.get(1), r.get(2)
        points, pre, stride = r.get(2), r.get(2), r.get(2)
        if not self.scope:
            return BAD_STATE
        inputs, rate = self.scope

        def volts(which, time):  # 400 Hz, 0.3 to 3.0 V; the others half of it
            wave = 1.65 + 1.35 * math.sin(2 * math.pi * 400 * time)
            return round((wave if which == 0 else wave / 2) / 3.3 * 4095)

        start, triggered = 0.01, False
        if source < 4:
            for i in range(20000):
                time = 0.01 + i / 1e6
                a, b = volts(source, time - 1e-6), volts(source, time)
                if (a > level >= b) if falling else (a < level <= b):
                    start, triggered = time, True
                    break
        out = bytearray([1 | triggered << 1])
        for point in range(points):
            for which in inputs:
                time = start + (point - pre) * stride / rate
                out += volts(which, time).to_bytes(2, "little")
        return bytes(out)

    def scope_stop(self, _):
        self.scope = None
        return b""

    # The generator

    def play(self, lines, rate, what):
        self.outputs.update(lines)
        for channel, line in lines.items():
            self.lines[channel] = line
        self.log(f"bench: {what} on {', '.join(str(PINS[c]) for c in lines)}")
        return int(rate).to_bytes(4, "little")

    def gen_pwm(self, r):
        channel, frequency, duty = r.get(1), r.get(4), r.get(2)
        if channel > 8:
            return BAD_RATE
        line = pwm(frequency, duty / 1000)
        return self.play({channel: line}, frequency, f"{frequency} Hz, {duty}/1000")

    def gen_uart(self, r):
        tx, flags, baud, bits = r.get(1), r.get(1), r.get(4), r.get(1)
        parity, stops, pause, data = chr(r.get(1)), r.get(1), r.get(2), r.rest()
        line = uart(data, baud, bits, parity, stops, pause / 1000, bool(flags & 4))
        what = f"UART {baud} {bits}{parity}{stops} loop {flags & 1} {data!r}"
        return self.play({tx: line}, baud * 8, what)

    def gen_i2c(self, r):
        scl, sda, flags, rate = r.get(1), r.get(1), r.get(1), r.get(4)
        address, pause, data = r.get(1), r.get(2), r.rest()
        if scl == sda:
            return BAD_REQUEST
        lines = i2c(address, data, rate, pause / 1000)
        what = f"I2C {rate} {address:#x} loop {flags & 1} {data.hex()}"
        return self.play(dict(zip((scl, sda), lines)), rate * 4, what)

    def gen_spi(self, r):
        sck, mosi, cs, mode = r.get(1), r.get(1), r.get(1), r.get(1)
        flags, rate, pause, data = r.get(1), r.get(4), r.get(2), r.rest()
        if len({sck, mosi, cs}) < 3:
            return BAD_REQUEST
        lines = dict(zip((sck, mosi, cs), spi(data, rate, mode, pause / 1000)))
        lines.pop(0xFF, None)
        what = f"SPI {rate} mode {mode} loop {flags & 1} {data.hex()}"
        return self.play(lines, rate * 4, what)

    def gen_replay(self, r):
        channels, _ = r.get(2), r.get(1)
        if not self.capture:
            return BAD_STATE
        self.log(f"bench: replay {channels:#x}")
        return self.capture["rate"].to_bytes(4, "little")

    def gen_stop(self, _):
        self.outputs.clear()
        self.lines = list(self.wired)
        self.log("bench: all outputs off")
        return b""

    # The big screen

    def screen(self, r):
        on = r.get(1)
        self.log(f"bench: big screen {'on' if on else 'off'}")
        self.capture = self.scope = None
        return b""

    def screen_key(self, r):
        self.log(f"bench: big screen key {r.get(1)}")
        return b""


def module(argv):
    v = vgm_v2.make_module()
    v.TASKS[TASK_BENCH] = "bench"
    v.Vgm.offered += (TASK_BENCH,)

    class JobsBench(v.Jobs):
        bench = None

        def run(self, task, data):
            if task != TASK_BENCH:
                return super().run(task, data)
            if not self.bench:
                self.bench = BenchModel(lambda text: print(text, flush=True))
            return False, self.bench.run(data)

    v.Jobs = JobsBench
    sys.argv = [str(ROOT / "flipperemu"), *argv]
    runpy.run_path(sys.argv[0], run_name="__main__")


# ---- the check ------------------------------------------------------------


def read_vcd(text):
    """({pin: name}, unit in seconds, [(time, {name: level})])"""
    scale = re.search(r"\$timescale (\d+)(\w+)", text)
    unit = int(scale[1]) * {"ms": 1e-3, "us": 1e-6, "ns": 1e-9, "ps": 1e-12}[scale[2]]
    names = {m[1]: m[2] for m in re.finditer(r"\$var wire 1 (\S) (\S+)", text)}
    steps = []
    for line in text.split("$enddefinitions $end")[1].split("\n"):
        words = line.split()
        if words:
            levels = {names[w[1]]: int(w[0]) for w in words[1:]}
            steps.append((int(words[0][1:]) * unit, levels))
    return names, unit, steps


def checks(firmware, shots=None, golden=False):
    import check_limit
    import fe_screen
    import vgm_check as base
    from files_check import CRASH, Bench, check, results

    class BenchV2(Bench):
        def bg(self, *args):
            cmd = [sys.executable, os.path.abspath(__file__), "module"]
            return subprocess.Popen(
                [*cmd, "-d", self.name, *map(str, args)],
                text=True,
                stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                env={**os.environ, "FLIPPEREMU_HOME": str(ROOT)},
            )

    check_limit.arm(600)
    bench = BenchV2("vgm-bench-check", firmware, 120)
    tmp = pathlib.Path(tempfile.mkdtemp())
    vgm = None
    taken = itertools.count(1)

    def press(*keys, hold=False):
        bench.fe("press", *(("--hold", 370) if hold else ()), *keys)
        time.sleep(0.3)  # for what they start

    def captured(count):
        """The capture was read to its end, for the count-th time"""
        ok = base.wait_for(lambda: vgm.out.count("bench: all read") >= count, 20)
        time.sleep(0.5)
        return ok

    def shot(name):
        if shots:
            shots.mkdir(parents=True, exist_ok=True)
            bench.fe("shot", shots / f"{next(taken):02}-{name}.png")

    def screen(name, label):
        """The screen is as in the file; its text is the same as ever."""
        path = GOLDEN / f"{name}.txt"
        shot(name)

        def same():
            bench.fe("shot", "--text", tmp / "now.txt")
            bits, _ = fe_screen.load(tmp / "now.txt")
            return path.exists() and fe_screen.differing(bits, *fe_screen.load(path)) == 0

        if golden:
            same()
            GOLDEN.mkdir(exist_ok=True)
            path.write_text((tmp / "now.txt").read_text())
        ok = bool(base.wait_for(same, 5))
        check(label, ok, "" if ok else (tmp / "now.txt").read_text())

    def new(text, count=1):
        """The module said this, this often so far"""
        return base.wait_for(lambda: vgm.out.count(text) >= count, 15)

    try:
        check("the device starts", bench.start(first=True))
        _, out = bench.fe("cli", "vgm la")
        check("`vgm la` says that there is no module", "not attached" in out, out)
        app = "/ext/apps/GPIO/vgm_bench.fap"
        code, out = bench.fe("app", app)
        check("the app starts without a module", code == 0 and "runs" in out, out)
        shot("warning")
        press("ok", "ok", "ok")
        shot("no-module")
        press("back", "back", "back")
        _, out = bench.fe("cli", "loader info")
        check("... and closes", "No application" in out, out)

        vgm = base.Module(bench, "--no-splash")
        check("the module is there", vgm.said("hello confirmed"), vgm.out)

        _, out = bench.fe("cli", "vgm la 1000000 100000")
        edges = {int(p): int(n) for p, n in re.findall(r"GPIO (\d+): (\d+) edges", out)}
        check(
            "`vgm la` counts the edges of every pin",
            "100000 samples at 1000000 Hz" in out
            and len(edges) == 11
            and edges.get(23) in (199, 200, 201)
            and re.search(r"GPIO 23: \d+ edges, high (49|50)%, 1000 Hz", out)
            and all(edges.get(pin, 0) > 100 for pin in (16, 17, 22))
            and all(edges.get(pin) == 0 for pin in (21, 24, 25, 26, 27, 28, 29)),
            out + vgm.out,
        )

        # Capture GPIO 16-23 at 1 MHz from a falling edge of the UART
        bench.fe("app", app)
        press("ok", "ok")
        shot("logic-setup")
        press("ok")
        check(
            "a capture goes to the module as it was set up",
            new("bench: capture 0xf at 1000000 for 50000, 5000 before the trigger"),
            vgm.out,
        )
        check("... and comes back", captured(2), vgm.out)
        screen("wave-all", "the whole capture shows")
        press("ok")
        shot("wave-menu")
        press("down", "down", "ok")  # Go to Trigger
        press(*["up"] * 5)
        screen("wave-trigger", "it zooms in at the trigger")
        press("down", hold=True)
        press("right", hold=True)
        press("ok", hold=True)
        press("right", hold=True)
        screen("wave-mark", "edges, a mark and the time from it")

        # Save it, and read the file
        press("ok", "down", "ok")
        shot("saved")
        press("ok", "back")
        folder = "/ext/apps_data/vgm_bench/captures"
        _, out = bench.fe("ls", folder)
        name = re.search(r"\d+_\d+\.vcd", out)
        if check("the capture is saved", name, out):
            bench.fe("pull", f"{folder}/{name[0]}", tmp / "capture.vcd")
            names, unit, steps = read_vcd((tmp / "capture.vcd").read_text())
            falls = [t for t, levels in steps if levels.get("GPIO16") == 0]
            clock = [t for t, levels in steps if levels.get("GPIO23") == 1]
            check(
                "... with its pins and times",
                sorted(names.values()) == ["GPIO16", "GPIO17", "GPIO22", "GPIO23"]
                and unit == 1e-6
                and abs(steps[-1][0] - 0.05) < 1e-6
                and any(abs(t - 0.005) < 1.5e-6 for t in falls)
                and all(abs(b - a - 0.001) < 2.5e-6 for a, b in zip(clock, clock[1:])),
                f"{names} {unit} {steps[:5]} {steps[-2:]}",
            )

        # Decoders come in the order of their names: 1-Wire, I2C, SPI, UART
        press("ok", *["up"] * 3, "ok")  # the menu remembers Save
        shot("decoders")
        press("up", "ok")
        shot("uart-setup")
        press("ok")
        screen("uart-list", "the UART decoder lists its bytes")
        press("ok")
        screen("uart-wave", "OK goes to a byte in the waveform")
        press("ok", "ok")
        press("down", "down", "ok")
        shot("i2c-setup")
        press("down", "right", "down", "right", "up", "up", "ok")
        screen("i2c-list", "the I2C decoder lists address and data")
        press("back", "back", "back")

        # Generator: 5 kHz on 23, read back
        press("down", "down", "ok")
        shot("generator")
        press("ok")
        shot("pwm")
        press("down", "down", *["right"], "up", "up", "ok")
        check("PWM on GPIO 23", new("bench: 5000 Hz, 500/1000 on 23"), vgm.out)
        press("ok", "back", "down", "ok")
        shot("uart-message")
        press("ok")
        check(
            "a UART message on GPIO 16",
            new("bench: UART 115200 8N1 loop 1 b'Hello' on 16"),
            vgm.out,
        )
        press("ok", "back", "back")
        press("up", "up", "ok", "ok")
        check("a second capture", captured(3), vgm.out)
        press("ok", "ok")
        press("down", "down", "ok", "ok")
        screen("read-back", "the analyzer reads the message that the generator sends")
        press("back", "back", "back")

        # The scope
        press("down", "ok")
        check("the scope starts", new("bench: scope 0x1 at 16000"), vgm.out)
        screen("scope", "it shows the sine wave, its size and frequency")
        press("right")
        check("... slower", new("bench: scope 0x1 at 8000"), vgm.out)
        press("back")

        # The Flipper as the big screen's remote control
        press("down", "down", "ok")
        shot("big-screen")
        press("right", "down", "ok")
        press("ok", hold=True)
        press("back")
        keys = re.findall(r"bench: big screen (.+)", vgm.out)
        check(
            "the big screen: on, its keys, off",
            keys == ["on", "key 4", "key 2", "key 5", "key 6", "off"],
            f"{keys}",
        )

        press("back")
        _, out = bench.fe("cli", "loader info")
        check("the app closes", "No application" in out, out)
        check("... and lets go of the pins", new("bench: all outputs off"), vgm.out)
        check("the module refused nothing", "refused" not in vgm.out, vgm.out)
        check("the link held all the time", "link lost" not in vgm.out, vgm.out)

        log = bench.uart_text(every=True)
        crashes = "\n".join(line for line in log.splitlines() if CRASH.search(line))
        check("no crash", not crashes, crashes)
    finally:
        if vgm:
            vgm.stop()
        bench.stop()
    failed = [label for label, ok in results if not ok]
    print(f"{len(results) - len(failed)}/{len(results)} passed")
    return 1 if failed else 0


def main(argv):
    if argv[:1] == ["module"]:
        return module(argv[1:])
    shots = golden = None
    while argv and argv[0].startswith("--"):
        option = argv.pop(0)
        if option == "--shots" and argv:
            shots = pathlib.Path(argv.pop(0)).resolve()
        elif option == "--golden":
            golden = True
        else:
            return __doc__
    return checks(argv[0], shots, golden) if len(argv) == 1 else __doc__


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
