#!/usr/bin/env python3
"""Check coprocessor protocol v2 in FlipperEmu.

    vgm_v2.py FIRMWARE.tgz [APP.fap ...]
                                    the check, exit status 0 = pass. The apps are
                                    put on the card, for a package without them
    vgm_v2.py module -d DEV vgm ... FlipperEmu's `vgm` command, as a v2 module

FlipperEmu's own Video Game Module (scripts/fe_vgm.py) is a version 1 module:
no capability hello, one chunk at a time, no events. This puts a version 2
module in its place, made of the same class, that does what
app/uart.c and app/coproc_link.c of the VGM firmware do. It is strict where the
real module is not: it confirms the chunks of a job only once a whole window of
them (or the last) is there, so a Flipper that sends one at a time fails.

Run it from FlipperEmu's folder, or set FLIPPEREMU_HOME.
"""

import os
import pathlib
import re
import runpy
import signal
import subprocess
import sys
import tempfile
import time
import zlib

ROOT = pathlib.Path(os.environ.get("FLIPPEREMU_HOME", os.getcwd())).resolve()
sys.path.insert(0, str(ROOT / "scripts"))

HELLO_TASK, TASK_HID, TASK_GPIO, TASK_EVENTS, TASK_BUS = 0xFF, 3, 4, 5, 7
TASKS = (0, 1, 2, TASK_HID, TASK_GPIO, TASK_EVENTS, TASK_BUS)
NOBODYS_TASK = 31
OP_EDGE = 4
WINDOW = 8
MAX_PAYLOAD = 4096


class Bus:
    """Task 7, as app/coproc_bus.h of the VGM firmware has it, with things on it:
    an I2C sensor (0x48) and a memory (0x50) on pins 16 and 17, an SPI flash
    that knows its ID on any pins, and a UART whose TX goes to its RX."""

    BREAKOUT = (16, 17, *range(21, 30))
    OK, BAD_PIN, BAD_OP, BAD_ARG, PIN_BUSY, NOT_OPEN, NO_ACK = range(7)
    PAIR_FREQ = 9

    def __init__(self):
        self.owner = {}  # pin: which bus has it
        self.pwm = {}  # pin: Hz
        self.received = []  # events of the UART
        self.memory = {0x48: bytearray(256), 0x50: bytearray(256)}
        self.memory[0x48][0:2] = bytes([0x19, 0x80])  # 25.5 degrees
        self.pointer = dict.fromkeys(self.memory, 0)

    def log(self, text):
        pass

    def release(self, pin):
        bus = self.owner.get(pin)
        self.pwm.pop(pin, None)
        self.owner = {p: b for p, b in self.owner.items() if b != bus}

    def take(self, bus, pins):
        if any(p not in self.BREAKOUT for p in pins) or len(set(pins)) != len(pins):
            return self.BAD_PIN
        if any(self.owner.get(p, bus) != bus for p in pins):
            return self.PIN_BUSY
        self.owner = {p: b for p, b in self.owner.items() if b != bus}
        for p in pins:
            self.owner[p] = bus
        return self.OK

    def record(self, op, data):
        def number(at, size=4):
            return int.from_bytes(data[at : at + size], "little")

        if op == 0x00 and len(data) == 1:
            if data[0] not in self.BREAKOUT:
                return self.BAD_PIN, b""
            self.release(data[0])
            return self.OK, b""
        if op == 0x10 and len(data) == 7:
            pin, hz = data[0], number(1)
            if pin in (24, 25):
                return self.BAD_PIN, b""
            if not hz or number(5, 2) > 10000:
                return self.BAD_ARG, b""
            if pin != 21 and self.pwm.get(pin ^ 1, hz) != hz:
                return self.PAIR_FREQ, b""
            status = self.take(f"pwm{pin}", [pin])
            if status == self.OK:
                self.pwm[pin] = hz
            return status, data[1:5] if status == self.OK else b""
        if op == 0x20 and len(data) == 6:
            sda, scl = data[0], data[1]
            if sda % 2 or scl != sda + 1:
                return self.BAD_PIN, b""
            bus = sda // 2 % 2
            status = self.take(f"i2c{bus}", [sda, scl])
            return status, bytes([bus]) + data[2:6] if status == self.OK else b""
        if op in (0x21, 0x22) and data:
            pins = [p for p, b in self.owner.items() if b == f"i2c{data[0]}"]
            if not pins:
                return self.NOT_OPEN, b""
            here = self.memory if 16 in pins else {}
            if op == 0x22:
                self.log(f"I2C scan on {min(pins)}")
                return self.OK, bytes(here)
            if len(data) < 5 or not (number(2, 2) or data[5:]):
                return self.BAD_ARG, b""
            memory = here.get(data[1])
            if memory is None:
                return self.NO_ACK, b""
            at = self.pointer[data[1]]
            if data[5:]:
                at = data[5]
                for byte in data[6:]:
                    memory[at % 256] = byte
                    at += 1
            out = bytes(memory[(at + i) % 256] for i in range(number(2, 2)))
            self.pointer[data[1]] = (at + len(out)) % 256
            return self.OK, out
        if op == 0x30 and len(data) == 9:
            if data[4] > 3 or data[0] == 0xFF:
                return self.BAD_ARG, b""
            status = self.take("spi", [p for p in data[:4] if p != 0xFF])
            return status, data[5:9] if status == self.OK else b""
        if op == 0x31 and len(data) >= 3:
            if "spi" not in self.owner.values():
                return self.NOT_OPEN, b""
            out = data[3:] if data[0] & 2 else b""
            answer = bytes([0xEF, 0x40, 0x18]) if data[3:4] == b"\x9f" else b""
            return self.OK, out + (answer + bytes(number(1, 2)))[: number(1, 2)]
        if op == 0x40 and len(data) == 6:
            status = self.take("uart", [data[0], data[1]])
            return status, data[2:6] if status == self.OK else b""
        if op == 0x41 and data:
            if "uart" not in self.owner.values():
                return self.NOT_OPEN, b""
            self.received.append(data)
            return self.OK, len(data).to_bytes(2, "little")
        return self.BAD_OP, b""

    def run(self, data):
        out = b""
        while data:
            size = int.from_bytes(data[1:3], "little")
            if len(data) < 3 + size:
                return None
            status, answer = self.record(data[0], data[3 : 3 + size])
            out += bytes([status]) + len(answer).to_bytes(2, "little") + answer
            data = data[3 + size :]
        return out


class Computer:
    """What is on the module's own USB-C port: task 3 types on it. Its Num Lock is
    on. Tells what it was given a line at a time."""

    SIZES = {1: 2, 2: 2, 4: 2, 5: 2, 6: 1, 7: 2, 8: 0, 9: 2, 10: 0, 11: 0}
    SHIFTED = dict(zip("1234567890-=,./", "!@#$%^&*()_+<>?", strict=True))

    def __init__(self, log):
        self.log = log
        self.held = set()
        self.text = ""
        self.moved = [0, 0]

    def say(self):
        if self.text:
            self.log(f"typed: {self.text}")
        self.text = ""

    def key(self, usage):
        shift = 0xE1 in self.held
        control = {0xE0: "ctrl", 0xE2: "alt", 0xE3: "gui"}
        mods = [name for code, name in control.items() if code in self.held]
        if 4 <= usage < 30:
            char = chr(ord("a") + usage - 4)
            char = char.upper() if shift else char
        elif usage in range(30, 57):
            char = "1234567890\n\x1b\b\t -=[]\\#;'`,./"[usage - 30]
            char = self.SHIFTED.get(char, char) if shift else char
        else:
            char = f"<{usage:x}>"
        if mods:
            self.say()
            self.log(f"keys: {'+'.join(mods)}+{char}")
        elif char == "\n":
            self.say()
        else:
            self.text += char

    def run(self, data):
        good, leds = True, b""
        while data:
            kind, size = data[0], int.from_bytes(data[1:3], "little")
            payload, data = data[3 : 3 + size], data[3 + size :]
            if self.SIZES.get(kind, size) != size:
                good = False
            elif kind == 1:
                usage = int.from_bytes(payload, "little")
                self.held.add(usage)
                if usage > 0xFF:
                    good = False
                elif not 0xE0 <= usage < 0xE8:
                    self.key(usage)
            elif kind == 2:
                self.held.discard(int.from_bytes(payload, "little"))
            elif kind == 4:
                step = [b - 256 if b > 127 else b for b in payload]
                self.moved = [a + b for a, b in zip(self.moved, step, strict=True)]
                self.log(f"pointer: {step[0]} {step[1]}, now {self.moved}")
            elif kind == 5:
                self.log(f"mouse button {payload[0]}: {'down' if payload[1] else 'up'}")
            elif kind == 7:
                self.log(f"media key: {int.from_bytes(payload, 'little'):x}")
            elif kind == 8:
                if self.held:
                    self.log(f"still held: {sorted(self.held)}")
                self.held.clear()
            elif kind == 11:
                leds = b"\1"
        return bytes([0 if good else 1]) + leds


def make_module():
    """fe_vgm with a version 2 Vgm and Jobs in it."""
    import fe_vgm as v

    v.TASKS.update({TASK_EVENTS: "events", HELLO_TASK: "hello", TASK_BUS: "bus"})

    class BreakoutV2(v.Breakout):
        def __init__(self, hold=None):
            super().__init__(hold)
            self.edges = {}
            self.pending = []
            self.bus = Bus()
            self.log = lambda text: None

        def record(self, op, pin, arg):
            if op == 0 and pin in v.BREAKOUT and arg < 4:
                mode = ("input", "output", "pull-up", "pull-down")[arg]
                self.log(f"GPIO {pin}: {mode}")
            if op == 1:
                self.log(f"GPIO {pin}: set to {arg}")
            if op == OP_EDGE and pin in v.BREAKOUT:
                if arg > 3:
                    return v.G_BAD_ARG, 0
                self.edges[pin] = arg
                return v.G_OK, 0
            before = self.mv(pin)
            result = super().record(op, pin, arg)
            after = self.mv(pin)
            if before != after and self.edges.get(pin, 0) & (1 if after else 2):
                now = int(time.monotonic() * 1e6) & 0xFFFFFFFF
                self.pending.append(
                    bytes([pin, 1 if after else 0]) + now.to_bytes(4, "little")
                )
            return result

        def run(self, data):
            for i in range(0, len(data) - 2, 3):
                if data[i] == 0:  # a pin's mode: it leaves its bus
                    self.bus.release(data[i + 1])
            return super().run(data)

    class JobsV2(v.Jobs):
        def run(self, task, data):
            if task == TASK_HID:
                return False, self.breakout.computer.run(data)
            if task != TASK_BUS:
                return super().run(task, data)
            result = self.breakout.bus.run(data)
            return result is None, result or b""

    class VgmV2(v.Vgm):
        offered = TASKS

        def __init__(self, *args, **kwargs):
            super().__init__(*args, **kwargs)
            self.jobs.breakout.log = self.jobs.breakout.bus.log = self.log
            self.jobs.breakout.computer = Computer(self.log)
            self.held = 0  # chunks of a job that are not confirmed yet
            self.most_held = 0
            self.result_window = {}
            self.events = set()
            self.event_id = 0
            self.pulse = None
            self.sure = 0.0

        def handshake(self, rate=v.BAUD):
            super().handshake(rate)
            self.held = 0
            self.sure = time.monotonic()
            self.events = set()
            tasks = sum(1 << t for t in self.offered)
            hello = (
                bytes([2, 1, 0, 0])
                + tasks.to_bytes(4, "little")
                + MAX_PAYLOAD.to_bytes(2, "little")
                + bytes([WINDOW, 3])
                + rate.to_bytes(4, "little")
            )
            self._send(v.coproc_frame(0, HELLO_TASK, v.FIRST | v.LAST, 0, 1, hello))
            self._wait_status("the hello")
            self.log("hello confirmed")

        def _status(self, error=0):
            if not self.holding:
                super()._status(error)

        def _handle(self, data):
            if data[0] != v.x.HEARTBEAT:
                self.sure = time.monotonic()
            super()._handle(data)

        def _is_it_there(self):
            """A Flipper that heard nothing for a quarter of a second (a busy
            computer paused this program) lets go, and waits for a call at 9600
            baud. This wire has no speed: the heartbeat that it begins with
            looks like one of the old link, again and again, where a real
            module has only noise. So ask for what only a link gives: an event
            that nobody wants is refused."""
            if time.monotonic() - self.sure > 0.5:
                self._chunks(0xFFFF, NOBODYS_TASK, v.REQUEST, b"", 1)

        holding = False

        def _job_chunk(self, data):
            job, task, flags, _, _, payload = v.coproc_fields(data)
            if flags & v.FIRST:
                self.result_window[job] = max(1, flags >> 4)
            # The chunk is taken as ever, but its status waits for the window
            self.holding = True
            if task == TASK_EVENTS and flags & v.LAST:
                self.events = {
                    t
                    for t in (TASK_HID, TASK_GPIO, TASK_BUS)
                    if int.from_bytes(payload, "little") >> t & 1
                }
                mask = sum(1 << t for t in self.events)
                self.inbound = None
                self.results.append((job, task, False, mask.to_bytes(4, "little")))
                self.log(f"events wanted: {sorted(self.events)}")
            else:
                super()._job_chunk(data)
            self.holding = False
            self.held += 1
            if self.held == WINDOW or flags & v.LAST:
                if self.held > self.most_held:
                    self.most_held = self.held
                    self.log(f"window: {self.held} chunks at once")
                while self.held:
                    self.held -= 1
                    self._status(0)

        def _chunks(self, job, task, extra, data, window):
            """A message, `window` chunks at a time. False: it was refused."""
            total = max(1, -(-len(data) // v.COPROC_MOST))
            waiting = 0
            refused = False
            for seq in range(total):
                flags = extra
                flags |= v.FIRST if seq == 0 else 0
                flags |= v.LAST if seq == total - 1 else 0
                piece = data[seq * v.COPROC_MOST : (seq + 1) * v.COPROC_MOST]
                self._send(v.coproc_frame(job, task, flags, seq, total, piece))
                waiting += 1
                if waiting == window or seq == total - 1:
                    while waiting:
                        waiting -= 1
                        try:
                            self._wait_status(f"chunk {seq + 1} of message {job}")
                        except v.x.Lost as e:
                            if "refused" not in str(e):
                                raise
                            refused = True
                    if refused:
                        return False
            return True

        def _send_results(self):
            self._is_it_there()
            while self.results:
                job, task, failed, data = self.results.pop(0)
                window = self.result_window.pop(job, 1)
                if self._chunks(job, task, v.FAILED if failed else 0, data, window):
                    self.counts["results"] += 1
                    if len(data) > v.COPROC_MOST:
                        self.log(f"result {job}: {window} chunks at a time")
                else:
                    self.log(f"result {job} was refused")
            breakout = self.jobs.breakout
            while TASK_BUS in self.events and breakout.bus.received:
                data = bytes([0x40, 0]) + breakout.bus.received.pop(0)
                self.event_id = self.event_id % 0xFFFF + 1
                if not self._chunks(self.event_id, TASK_BUS, v.REQUEST, data, 1):
                    self.events.discard(TASK_BUS)
            if TASK_GPIO in self.events:
                # Somebody presses a button on pin 22, twice a second
                now = time.monotonic()
                if 22 in breakout.edges and now - (self.pulse or 0) > 0.5:
                    self.pulse = now
                    level = 0 if breakout.hold.get(22) else v.VDD_MV
                    breakout.hold[22] = level
                    if breakout.edges[22] & (1 if level else 2):
                        stamp = int(now * 1e6) & 0xFFFFFFFF
                        breakout.pending.append(
                            bytes([22, 1 if level else 0]) + stamp.to_bytes(4, "little")
                        )
                if breakout.pending:
                    data = b"".join(breakout.pending)
                    breakout.pending.clear()
                    self.event_id = self.event_id % 0xFFFF + 1
                    if not self._chunks(self.event_id, TASK_GPIO, v.REQUEST, data, 1):
                        self.events.discard(TASK_GPIO)
                        self.log("events of GPIO are not wanted any more")

    v.Vgm, v.Breakout, v.Jobs = VgmV2, BreakoutV2, JobsV2
    return v


SCRIPT = """
let vgm = require("vgm");
let hex = function (buf) {
    let bytes = Uint8Array(buf);
    let text = "";
    for (let i = 0; i < bytes.length; i++) text += " " + bytes[i].toString(16);
    return text;
};
let i2c = vgm.i2c(16, 17);
print("scan", i2c.scan().length, "at", i2c.speed);
print("sensor" + hex(i2c.writeRead(0x48, [0], 2)));
print("memory", i2c.write(0x50, [32, 7, 8, 9]), hex(i2c.writeRead(0x50, [32], 3)));
print("nobody", i2c.isDeviceReady(0x51), i2c.read(0x51, 4) === undefined);
let spi = vgm.spi({ sck: 21, mosi: 22, miso: 23, cs: 24 });
print("flash" + hex(spi.writeThenRead([0x9f], 3)), "at", spi.speed);
print("duplex" + hex(spi.writeRead([1, 2, 3])));
print("pwm", vgm.pwm(26, 1000, 25));
let uart = vgm.uart(28, 29, 9600);
uart.write("over the pins");
print("uart", uart.readAny(2000), uart.readAny(0) === undefined);
uart.write([1, 2, 200]);
print("bytes" + hex(uart.readBytes(3, 2000)));
vgm.release(16);
vgm.gpioMode(16, "out");
vgm.gpioMode(17, "out");
vgm.gpioWriteMany([16, 17], [true, false]);
let levels = vgm.gpioReadMany([16, 17]);
print("levels", levels[0], levels[1]);
vgm.gpioWatch(22, "rise");
let edge = vgm.gpioNextEdge(5000);
print("edge", edge.pin, edge.level, edge.time > 0);
vgm.gpioWatch(22, "none");
print("done");
"""
SCRIPT_SAYS = (
    "scan 2 at 100000",
    "sensor 19 80",
    "memory true  7 8 9",
    "nobody false true",
    "flash ef 40 18 at 1000000",
    "duplex 1 2 3",
    "pwm 1000",
    "uart over the pins true",
    "bytes 1 2 c8",
    "levels true false",
    "edge 22 true true",
    "done",
)


def module(argv):
    make_module()  # replaces the classes in the module that the launcher imports
    sys.argv = [str(ROOT / "flipperemu"), *argv]
    runpy.run_path(sys.argv[0], run_name="__main__")


def pointer(out):
    """Where the computer's pointer is"""
    moves = re.findall(r"now \[(-?\d+), (-?\d+)\]", out)
    return [int(n) for n in moves[-1]] if moves else [0, 0]


BAD_KB_SCRIPT = """ID 1234:5678 Some:Thing
STRING Hello, VGM! 50%
ENTER
CTRL a
MOUSEMOVE 10 -5
MEDIA PLAY
ALTCHAR 0065
STRINGLN  is what ALT codes give
"""
BAD_KB_SETTINGS = """Filetype: Flipper BadUSB Settings File
Version: 1
layout: /ext/badusb/assets/layouts/en-US.kl
interface: 2
"""


def checks(firmware, apps):
    import check_limit
    import vgm_check as base
    from fe_cli import FlipperCli, usb_endpoint
    from fe_monitor import Monitor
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
    bench = BenchV2("vgm-v2-check", firmware, 120)
    tmp = pathlib.Path(tempfile.mkdtemp())
    vgm = None
    try:
        imu = ("--spi", "imu@7")
        check("the device starts", bench.start(first=True, more=imu))
        _, out = bench.fe("cli", "vgm info")
        check("`vgm info` says that there is no module", "not attached" in out, out)

        text = tmp / "mirror.txt"
        vgm = base.Module(bench, "--no-splash", "--text", text)
        check("the Flipper confirms the hello", vgm.said("hello confirmed"), vgm.out)
        check("the screen stream runs", vgm.said("screen stream: on HDMI"), vgm.out)

        def info(seconds=5):
            """`vgm info`, once there is a link: it goes when a busy computer
            keeps the module from saying anything for a quarter of a second"""
            said = []

            def linked():
                said.append(bench.fe("cli", "vgm info")[1])
                return "Flipware" in said[-1]

            base.wait_for(linked, seconds)
            return said[-1]

        out = info()
        check(
            "`vgm info` has the hello: version, protocol, window, events",
            "Flipware 1.0.0" in out
            and "protocol v2, 2000000 baud, window 8, events yes" in out
            and "tasks 0xbf, up to 4096 bytes" in out,
            out,
        )

        streams = vgm.out.count("screen stream: on HDMI")
        vgm.proc.send_signal(signal.SIGSTOP)
        time.sleep(0.6)
        vgm.proc.send_signal(signal.SIGCONT)
        base.wait_for(lambda: vgm.out.count("screen stream: on HDMI") > streams, 5)
        out = info()
        check(
            "a module that was quiet for too long is back in a moment",
            vgm.out.count("screen stream: on HDMI") > streams and "Flipware" in out,
            out + vgm.out,
        )

        ref = bytes((i * 7 + i // 13) & 0xFF for i in range(4000))
        (tmp / "ref.bin").write_bytes(ref)
        (tmp / "big.bin").write_bytes(ref * 2)
        bench.fe("push", tmp / "ref.bin", tmp / "big.bin", "/ext/")
        _, out = bench.fe("cli", "storage crc32 /ext/ref.bin")
        check(
            "a job goes out eight chunks at a time",
            f"{zlib.crc32(ref):08x} (offloaded" in out
            and vgm.said("window: 8 chunks at once", 1),
            out + vgm.out,
        )
        _, out = bench.fe("cli", "storage crc32 /ext/big.bin")
        check(
            "a job bigger than the module takes is done by the Flipper",
            f"{zlib.crc32(ref * 2):08x} (local" in out,
            out,
        )
        _, out = bench.fe("cli", "storage heatshrink /ext/ref.bin")
        check(
            "a result comes back three chunks at a time, whole",
            "round trip: ok" in out
            and re.search(r"decompress:.*offloaded", out)
            and vgm.said("3 chunks at a time", 1),
            out + vgm.out,
        )

        # Events, seen by the CLI; the stream goes on beside them
        monitor = Monitor(str(bench.dir / "monitor.sock"))
        try:
            cli = FlipperCli(usb_endpoint(monitor))
        finally:
            monitor.close()
        try:
            cli.read_until_prompt(15)
            six = r"(GPIO 22: \d, \+\d+ us\s+){6}"
            found, out = cli.watch("vgm gpio 22 watch", six, timeout=15)
        finally:
            cli.close()
        check("a pin's edges are asked for", vgm.said("events wanted: [4]"), vgm.out)
        edges = re.findall(r"GPIO 22: ([01]), \+(\d+) us", out)
        check(
            "... and they arrive in turn, half a second apart",
            found
            and all(a[0] != b[0] for a, b in zip(edges, edges[1:]))
            and all(400000 < int(us) < 1500000 for _, us in edges[1:]),
            out + vgm.out,
        )
        _, out = bench.fe("cli", "vgm gpio 16 mode out", "vgm gpio 16 write 1")
        _, out = bench.fe("cli", "vgm gpio 16 read")
        check("jobs still work after that", "GPIO 16: 1" in out, out)

        _, out = bench.fe("cli", "vgm speed")
        ms = r" +\d+\.\d\d ms"
        check(
            "the benchmark times every job on both sides",
            all(
                re.search(
                    rf"^{job} *{ms}{ms}  the (VGM|Flipper) wins", out, re.MULTILINE
                )
                for job in ("CRC-32", "Compress", "Decompress")
            )
            and re.search(rf"^SHA-256 *{ms}  over{ms}", out, re.MULTILINE)
            and re.search(rf"^Smallest job{ms}", out, re.MULTILINE),
            out,
        )

        # Buses and PWM, from the CLI
        _, out = bench.fe("cli", "vgm gpio all")
        check(
            "all pins are read with one job",
            len(re.findall(r"GPIO \d\d: [01]", out)) == 11 and "GPIO 16: 1" in out,
            out,
        )
        _, out = bench.fe(
            "cli",
            "vgm i2c 16 17 scan",
            "vgm i2c 16 17 read 0x48 0 2",
            "vgm i2c 16 17 write 0x50 0x10 1 2 0xfe",
            "vgm i2c 16 17 read 0x50 0x10 3",
            "vgm i2c 16 17 read 0x51 0 1",
            "vgm i2c 17 22 scan",
        )
        check(
            "I2C: scan, a sensor, a memory, and what isn't there",
            re.search(r"devices: 2\s+48 50\s", out)
            and re.search(r"^19 80\s*$", out, re.MULTILINE)
            and "4 bytes written" in out
            and re.search(r"^01 02 fe\s*$", out, re.MULTILINE)
            and "no answer from the I2C device" in out
            and "this pin can't do that" in out,
            out,
        )
        _, out = bench.fe(
            "cli",
            "vgm spi 21 22 23 24 0 1000000 3 0x9f",
            "vgm pwm 26 1000 12.5",
            "vgm pwm 27 2000 50",
            "vgm release 26",
            "vgm pwm 27 2000 50",
            "vgm pwm 5 2000 50",
            "vgm release 27",
            "vgm pwm 26 2000",
        )
        check(
            "SPI: the flash's ID", re.search(r"^ef 40 18\s*$", out, re.MULTILINE), out
        )
        check(
            "PWM: a pair shares its frequency until a pin is released",
            "GPIO 26: 1000 Hz, 12.50 %" in out
            and "another PWM frequency" in out
            and out.count("GPIO 27: 2000 Hz, 50.00 %") == 1
            and "this pin can't do that" in out
            and "Usage:" in out,
            out,
        )
        monitor = Monitor(str(bench.dir / "monitor.sock"))
        try:
            cli = FlipperCli(usb_endpoint(monitor))
        finally:
            monitor.close()
        try:
            cli.read_until_prompt(15)
            command = "vgm uart 28 29 115200"
            _, out = cli.watch(command, "Ctrl.C to stop", timeout=15, stop=False)
            cli.write(b"hello, pins")
            found, out = cli.watch(None, "hello, pins", timeout=15)
        finally:
            cli.close()
        check("UART: what is typed comes back over the pins", found, out)

        # The GPIO app: "Video Game Module" is the last line of its menu
        shots = bench.dir / "screens"
        shots.mkdir(exist_ok=True)

        def press(name, *keys):
            bench.fe("press", *keys)
            time.sleep(0.5)
            bench.fe("shot", shots / f"{name}.png")

        hellos = vgm.out.count("hello confirmed")
        bench.fe("cli", "loader open GPIO")
        time.sleep(1)
        press("gpio", "up", "ok")
        base.wait_for(lambda: vgm.out.count("hello confirmed") > hellos, 20)
        check(
            "GPIO app: the link is back for the module's screen",
            vgm.out.count("hello confirmed") > hellos,
            vgm.out,
        )
        time.sleep(1)
        press("vgm", "down")
        press("pins", "ok")
        press("output", "right", "up", "ok")
        check(
            "GPIO app: a pin is made an output and set",
            vgm.said("GPIO 17: output", 5) and vgm.said("GPIO 17: set to 1", 5),
            vgm.out,
        )
        press("vgm-again", "back")
        check(
            "GPIO app: it is an input again after that",
            vgm.said("GPIO 17: input", 5),
            vgm.out,
        )
        press("scan", "down", "ok")
        check("GPIO app: I2C scan", vgm.said("I2C scan on 16", 5), vgm.out)
        press("firmware", "back", "up", "up", "ok")
        press("closed", "back", "back", "back", "back")
        base.wait_for(lambda: vgm.out.count("hello confirmed") > hellos + 1, 20)

        # Bad KB types on the module's port, and the CLI goes on beside it
        (tmp / "vgm.txt").write_text(BAD_KB_SCRIPT)
        (tmp / "settings").write_text(BAD_KB_SETTINGS)
        bench.fe("push", tmp / "vgm.txt", "/ext/badusb/vgm.txt")
        bench.fe("push", tmp / "settings", "/ext/badusb/.badkb.settings")
        bench.fe("cli", 'loader open "Bad KB" /ext/badusb/vgm.txt')
        time.sleep(1)
        press("bad-kb", "ok")
        _, out = bench.fe("cli", "loader info")
        check(
            "Bad KB runs, and the CLI answers meanwhile",
            "Bad KB" in out,
            out,
        )
        check(
            "Bad KB: text, a shortcut, the mouse, a media key and an ALT code",
            vgm.said("is what ALT codes give", 20)
            and "typed: Hello, VGM! 50%" in vgm.out
            and "keys: ctrl+a" in vgm.out
            and "pointer: 10 -5" in vgm.out
            and "media key: b0" in vgm.out
            and "keys: alt+<62>" in vgm.out
            and "<53>" not in vgm.out  # Num Lock is on, and stays on
            and "still held" not in vgm.out,
            vgm.out[-6000:],
        )
        press("bad-kb-done", "back", "back", "back")

        # The remote, with the module's motion sensor
        for app in apps:
            bench.fe("push", app, "/ext/apps/GPIO/VGM/")
        bench.fe("cli", "loader open /ext/apps/GPIO/VGM/hid_vgm.fap")
        time.sleep(2)
        press("remote", *["down"] * 8)
        press("air-mouse", "ok")
        time.sleep(2)
        before = vgm.out.count("pointer:")
        press("air-mouse-active", "ok")
        check(
            "remote: a click",
            vgm.said("mouse button 0: down", 5) and vgm.said("mouse button 0: up", 5),
            vgm.out[-3000:],
        )
        check(
            "air mouse: still while it isn't moved", before == vgm.out.count("pointer:")
        )
        for name, motion, good in (
            (
                "a turn to the right",
                "gyro-z=-40000",
                lambda x, y: x > 50 and abs(y) < 5,
            ),
            ("a nod down", "gyro-y=40000", lambda x, y: abs(x) < 5 and y > 50),
        ):
            start = pointer(vgm.out)
            bench.fe("vgm", "--imu", motion)
            time.sleep(0.5)
            bench.fe("vgm", "--imu", motion.split("=")[0] + "=0")
            time.sleep(0.3)
            end = pointer(vgm.out)
            step = [b - a for a, b in zip(start, end, strict=True)]
            check(f"air mouse: {name} moves the pointer", good(*step), str(step))
        bench.fe("press", "--hold", "1000", "back")
        press("remote-closed", "back", "back")

        # The same from a script
        (tmp / "vgm.js").write_text(SCRIPT)
        bench.fe("push", tmp / "vgm.js", "/ext/vgm.js")
        _, out = bench.fe("cli", "js /ext/vgm.js")
        for line in SCRIPT_SAYS:
            check(f"script: {line}", line in out, out)

        check(
            "the link was lost only when the GPIO app cut it, twice",
            vgm.out.count("hello confirmed") == hellos + 2,
            vgm.out[-4000:],
        )

        # A module that restarts says hello again
        bench.fe("cli", "gpio mode PC1 1")
        bench.fe("cli", "gpio set PC1 0")
        check("RUN low: the module is in reset", vgm.said("RUN held low"), vgm.out)
        time.sleep(1)
        _, out = bench.fe("cli", "vgm info")
        check("the Flipper sees it gone", "not attached" in out, out)
        bench.fe("cli", "gpio set PC1 1")
        base.wait_for(lambda: vgm.out.count("hello confirmed") > hellos + 2, 20)
        bench.fe("cli", "gpio mode PC1 0")
        out = info()
        check("RUN high: it says hello again", "Flipware 1.0.0" in out, out + vgm.out)

        log = bench.uart_text(every=True)
        crashes = "\n".join(line for line in log.splitlines() if CRASH.search(line))
        check("no crash", not crashes, crashes)
    finally:
        if vgm:
            vgm.stop()
            (bench.dir / "vgm-module.log").write_text(vgm.out)
        bench.stop()
    failed = [label for label, ok in results if not ok]
    print(f"{len(results) - len(failed)}/{len(results)} passed")
    return 1 if failed else 0


if __name__ == "__main__":
    if len(sys.argv) > 2 and sys.argv[1] == "module":
        module(sys.argv[2:])
    elif len(sys.argv) > 1:
        sys.exit(checks(sys.argv[1], sys.argv[2:]))
    else:
        sys.exit(__doc__)
