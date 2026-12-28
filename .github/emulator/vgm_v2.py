#!/usr/bin/env python3
"""Check coprocessor protocol v2 in FlipperEmu.

    vgm_v2.py FIRMWARE.tgz          the check, exit status 0 = pass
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
import subprocess
import sys
import tempfile
import time
import zlib

ROOT = pathlib.Path(os.environ.get("FLIPPEREMU_HOME", os.getcwd())).resolve()
sys.path.insert(0, str(ROOT / "scripts"))

HELLO_TASK, TASK_HID, TASK_GPIO, TASK_EVENTS = 0xFF, 3, 4, 5
OP_EDGE = 4
WINDOW = 8
MAX_PAYLOAD = 4096


def make_module():
    """fe_vgm with a version 2 Vgm and Jobs in it."""
    import fe_vgm as v

    v.TASKS.update({TASK_EVENTS: "events", HELLO_TASK: "hello"})

    class BreakoutV2(v.Breakout):
        def __init__(self, hold=None):
            super().__init__(hold)
            self.edges = {}
            self.pending = []

        def record(self, op, pin, arg):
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

    class VgmV2(v.Vgm):
        offered = (0, 1, 2, TASK_HID, TASK_GPIO, TASK_EVENTS)

        def __init__(self, *args, **kwargs):
            super().__init__(*args, **kwargs)
            self.held = 0  # chunks of a job that are not confirmed yet
            self.most_held = 0
            self.result_window = {}
            self.events = set()
            self.event_id = 0
            self.pulse = None

        def handshake(self, rate=v.BAUD):
            super().handshake(rate)
            self.held = 0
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
                    for t in (TASK_HID, TASK_GPIO)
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

    v.Vgm, v.Breakout = VgmV2, BreakoutV2
    return v


def module(argv):
    make_module()  # replaces the classes in the module that the launcher imports
    sys.argv = [str(ROOT / "flipperemu"), *argv]
    runpy.run_path(sys.argv[0], run_name="__main__")


def checks(firmware):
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
        check("the device starts", bench.start(first=True))
        _, out = bench.fe("cli", "vgm info")
        check("`vgm info` says that there is no module", "not attached" in out, out)

        text = tmp / "mirror.txt"
        vgm = base.Module(bench, "--no-splash", "--text", text)
        check("the Flipper confirms the hello", vgm.said("hello confirmed"), vgm.out)
        check("the screen stream runs", vgm.said("screen stream: on HDMI"), vgm.out)
        _, out = bench.fe("cli", "vgm info")
        check(
            "`vgm info` has the hello: version, protocol, window, events",
            "Flipware 1.0.0" in out
            and "protocol v2, 2000000 baud, window 8, events yes" in out
            and "tasks 0x3f, up to 4096 bytes" in out,
            out,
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
            "a result comes back six chunks at a time, whole",
            "round trip: ok" in out
            and re.search(r"decompress:.*offloaded", out)
            and vgm.said("6 chunks at a time", 1),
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

        check("the link held all the time", "link lost" not in vgm.out, vgm.out)

        # A module that restarts says hello again
        bench.fe("cli", "gpio mode PC1 1")
        bench.fe("cli", "gpio set PC1 0")
        check("RUN low: the module is in reset", vgm.said("RUN held low"), vgm.out)
        time.sleep(1)
        _, out = bench.fe("cli", "vgm info")
        check("the Flipper sees it gone", "not attached" in out, out)
        bench.fe("cli", "gpio set PC1 1")
        base.wait_for(lambda: vgm.out.count("hello confirmed") >= 2, 20)
        bench.fe("cli", "gpio mode PC1 0")
        _, out = bench.fe("cli", "vgm info")
        check("RUN high: it says hello again", "Flipware 1.0.0" in out, out + vgm.out)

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


if __name__ == "__main__":
    if len(sys.argv) > 2 and sys.argv[1] == "module":
        module(sys.argv[2:])
    elif len(sys.argv) == 2:
        sys.exit(checks(sys.argv[1]))
    else:
        sys.exit(__doc__)
