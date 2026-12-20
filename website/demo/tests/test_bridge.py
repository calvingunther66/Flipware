"""Tests for bridge.py against a fake FlipperEmu: a launcher script that only
logs what it was told, and a fake front-panel socket that speaks the link of
FlipperEmu's docs/PANEL_LINK.md.  No QEMU needed.

    python3 -m unittest discover -s website/demo/tests -v
"""

import asyncio
import contextlib
import json
import os
import pathlib
import socket
import stat
import subprocess
import sys
import tempfile
import time
import unittest

from websockets.asyncio.client import connect
from websockets.exceptions import ConnectionClosed

HERE = pathlib.Path(__file__).resolve().parent
BRIDGE = HERE.parent / "bridge.py"
sys.path.insert(0, str(HERE.parent))
import bridge  # noqa: E402

LAUNCHER = """#!/bin/sh
echo "$@" >> "$FAKE_LOG"
exit 0
"""


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def picture(seed):
    return bytes((seed + i) & 0xFF for i in range(bridge.LCD_BYTES))


class FakePanel:
    """What QEMU's panel socket does: hello and the state on connecting, then
    lines of the link; it keeps what the program sends"""

    def __init__(self, path):
        self.path = path
        self.received = []
        self.writer = None
        self.connected = asyncio.Event()

    async def start(self):
        self.server = await asyncio.start_unix_server(self._client, str(self.path))

    async def _client(self, reader, writer):
        self.writer = writer
        writer.write(b"hello flipperemu panel 1\nrunning 1\n")
        writer.write(b"backlight 200\n")
        writer.write(b"lcd " + picture(1).hex().encode() + b"\n")
        await writer.drain()
        self.connected.set()
        while line := await reader.readline():
            self.received.append(line.decode().strip())

    async def lcd(self, seed):
        self.writer.write(b"lcd " + picture(seed).hex().encode() + b"\n")
        await self.writer.drain()

    async def close(self):
        self.server.close()


class BridgeCase(unittest.IsolatedAsyncioTestCase):
    snapshot = True
    seconds = "30"

    async def asyncSetUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        home = pathlib.Path(self.tmp.name)
        (home / "devices" / "demo").mkdir(parents=True)
        if self.snapshot:
            (home / "devices" / "demo" / "snapshots" / "demo").mkdir(parents=True)
        launcher = home / "flipperemu"
        launcher.write_text(LAUNCHER)
        launcher.chmod(launcher.stat().st_mode | stat.S_IEXEC)
        self.log = home / "launcher.log"
        self.panel = FakePanel(home / "devices" / "demo" / "panel.sock")
        await self.panel.start()
        self.port = free_port()
        env = dict(
            os.environ,
            FLIPPEREMU_HOME=str(home),
            PORT=str(self.port),
            FAKE_LOG=str(self.log),
            SESSION_SECONDS=self.seconds,
            IDLE_SECONDS="20",
            DEMO_FIRMWARE="/nonexistent.tgz",
        )
        self.proc = subprocess.Popen(
            [sys.executable, str(BRIDGE)],
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
        )
        for _ in range(100):
            try:
                socket.create_connection(("127.0.0.1", self.port), 0.2).close()
                break
            except OSError:
                await asyncio.sleep(0.1)

    async def asyncTearDown(self):
        self.proc.kill()
        self.proc.wait()
        self.proc.stdout.close()
        await self.panel.close()
        self.tmp.cleanup()

    def url(self, path="/ws"):
        return f"ws://127.0.0.1:{self.port}{path}"

    async def messages(self, ws, until, limit=60):
        """Read until a message makes `until` true; return all that came"""
        got = []
        for _ in range(limit):
            m = await asyncio.wait_for(ws.recv(), 10)
            got.append(m)
            if until(m):
                return got
        self.fail(f"never got what was waited for: {got[-5:]}")


class Pure(unittest.TestCase):
    def test_image_builds_the_emulator_ci_builds(self):
        pin = (
            (HERE.parents[2] / ".github" / "emulator" / "flipperemu.pin")
            .read_text()
            .strip()
        )
        dockerfile = (HERE.parent / "Dockerfile").read_text()
        self.assertIn(f"ARG FLIPPEREMU_REF={pin}\n", dockerfile)

    def test_input(self):
        self.assertEqual(bridge.parse_input("press ok"), ("press", "ok"))
        self.assertEqual(bridge.parse_input("release back"), ("release", "back"))
        for bad in (
            "press power",
            "press",
            "press ok ok",
            "press ok; rm -rf /",
            "PRESS ok",
            "",
            "x" * 100,
            b"press ok",
            None,
            "hello me",
        ):
            self.assertIsNone(bridge.parse_input(bad), bad)

    def test_panel_lines(self):
        self.assertEqual(
            bridge.parse_panel_line("lcd " + "ff" * 1024), ("lcd", b"\xff" * 1024)
        )
        self.assertIsNone(bridge.parse_panel_line("lcd ff"))
        self.assertIsNone(bridge.parse_panel_line("lcd zz"))
        self.assertEqual(bridge.parse_panel_line("backlight 300"), ("backlight", 255))
        self.assertEqual(bridge.parse_panel_line("backlight 0"), ("backlight", 0))
        self.assertEqual(bridge.parse_panel_line("power 0"), ("power", False))
        self.assertEqual(bridge.parse_panel_line("halted 0x080123b0"), ("halted", None))
        self.assertIsNone(bridge.parse_panel_line("led ff0000"))

    def test_rate(self):
        limit = bridge.RateLimit(3)
        self.assertEqual(
            [limit.allow(100.0) for _ in range(5)], [True] * 3 + [False] * 2
        )
        self.assertTrue(limit.allow(101.0))


class Stream(BridgeCase):
    async def test_picture_and_state(self):
        async with connect(self.url()) as ws:
            got = await self.messages(ws, lambda m: isinstance(m, bytes))
            frames = [m for m in got if isinstance(m, bytes)]
            self.assertEqual(frames[0], bytes([bridge.FRAME]) + picture(1))
            texts = [json.loads(m) for m in got if isinstance(m, str)]
            self.assertIn({"t": "state", "state": "running"}, texts)
            await self.panel.lcd(7)
            got = await self.messages(
                ws, lambda m: m == bytes([bridge.FRAME]) + picture(7)
            )
            self.assertIsInstance(got[-1], bytes)
        args = self.log.read_text().splitlines()[0]
        self.assertEqual(
            args, "-d demo snapshot load demo --headless --detach --audio none"
        )

    async def test_backlight(self):
        async with connect(self.url()) as ws:
            got = await self.messages(
                ws, lambda m: m == json.dumps({"t": "backlight", "v": 200})
            )
            self.assertTrue(got)

    async def test_buttons(self):
        async with connect(self.url()) as ws:
            await self.messages(ws, lambda m: isinstance(m, bytes))
            for text in (
                "press ok",
                "release ok",
                "press power",
                "press ok;ls",
                "hello me",
                "refresh",
                "watch /machine/soc/usb attached",
                "press up",
            ):
                await ws.send(text)
            await asyncio.sleep(0.5)
        await asyncio.sleep(0.5)
        buttons = [m for m in self.panel.received if not m.startswith("hello")]
        # what the page may send gets through, nothing else does, and the
        # button still held when the page went is let go
        self.assertEqual(buttons, ["press ok", "release ok", "press up", "release up"])

    async def test_one_visitor(self):
        async with connect(self.url()) as ws:
            await self.messages(ws, lambda m: isinstance(m, bytes))
            async with connect(self.url()) as other:
                with self.assertRaises(ConnectionClosed) as caught:
                    await asyncio.wait_for(other.recv(), 5)
                self.assertEqual(caught.exception.rcvd.code, 1013)

    async def test_http(self):
        reader, writer = await asyncio.open_connection("127.0.0.1", self.port)
        writer.write(b"GET /ping HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n")
        data = await reader.read()
        self.assertIn(b"200 OK", data)
        writer.close()
        reader, writer = await asyncio.open_connection("127.0.0.1", self.port)
        writer.write(b"GET /admin HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n")
        self.assertIn(b"404", await reader.read())
        writer.close()

    async def test_ends_when_the_visitor_goes(self):
        async with connect(self.url()) as ws:
            await self.messages(ws, lambda m: isinstance(m, bytes))
        for _ in range(100):
            if self.proc.poll() is not None:
                break
            await asyncio.sleep(0.1)
        self.assertEqual(self.proc.poll(), 0)
        self.assertIn("-d demo stop", self.log.read_text().splitlines())

    async def test_power_off(self):
        async with connect(self.url()) as ws:
            await self.messages(ws, lambda m: isinstance(m, bytes))
            self.panel.writer.write(b"power 0\n")
            await self.panel.writer.drain()
            got = await self.messages(
                ws, lambda m: m == json.dumps({"t": "state", "state": "off"})
            )
            self.assertTrue(got)

    async def test_idle_frame_latency(self):
        async with connect(self.url()) as ws:
            await self.messages(ws, lambda m: isinstance(m, bytes))
            await asyncio.sleep(bridge.SEND_EVERY * 2)
            t0 = time.monotonic()
            await self.panel.lcd(42)
            await self.messages(ws, lambda m: m == bytes([bridge.FRAME]) + picture(42))
            elapsed = time.monotonic() - t0
            self.assertLess(elapsed, bridge.SEND_EVERY * 0.7)


class _FakeWS:
    def __init__(self, on_send=None):
        self.sent = []
        self.closed = None
        self.on_send = on_send
        self.event = asyncio.Event()

    async def send(self, msg):
        t = time.monotonic()
        if self.on_send:
            await self.on_send(msg)
        self.sent.append((t, msg))
        self.event.set()

    async def close(self, code=1000, reason=""):
        self.closed = (code, reason)


class SendPacing(unittest.IsolatedAsyncioTestCase):
    async def _wait_for(self, ws, pred, timeout=2.0):
        end = time.monotonic() + timeout
        while True:
            for t, msg in ws.sent:
                if pred(msg):
                    return t, msg
            ws.event.clear()
            left = end - time.monotonic()
            if left <= 0:
                self.fail("timed out waiting for expected WebSocket message")
            await asyncio.wait_for(ws.event.wait(), left)

    async def test_no_lost_wakeup_during_ws_send(self):
        emu = bridge.Emulator()
        emu.state = "running"
        emu.frame = picture(1)
        injected = False
        t_inject = None

        async def on_send(msg):
            nonlocal injected, t_inject
            if isinstance(msg, bytes) and not injected:
                injected = True
                t_inject = time.monotonic()
                emu.frame = picture(2)
                emu.changed.set()
                await asyncio.sleep(0.01)

        ws = _FakeWS(on_send=on_send)
        session = bridge.Session(emu, seconds=30)
        task = asyncio.create_task(session._send(ws, time.monotonic() + 30))
        try:
            t_second, _ = await self._wait_for(
                ws, lambda m: m == bytes([bridge.FRAME]) + picture(2)
            )
            self.assertLess(t_second - t_inject, 0.15)
        finally:
            task.cancel()
            with contextlib.suppress(asyncio.CancelledError):
                await task

    async def test_burst_frames_capped_at_send_every(self):
        emu = bridge.Emulator()
        emu.state = "running"
        ws = _FakeWS()
        session = bridge.Session(emu, seconds=30)
        task = asyncio.create_task(session._send(ws, time.monotonic() + 30))
        try:
            await self._wait_for(
                ws, lambda m: m == json.dumps({"t": "state", "state": "running"})
            )
            for i in range(1, 21):
                emu.frame = picture(i)
                emu.changed.set()
                await asyncio.sleep(0.005)
            await self._wait_for(ws, lambda m: m == bytes([bridge.FRAME]) + picture(20))
            frames = [(t, m) for t, m in ws.sent if isinstance(m, bytes)]
            self.assertEqual(frames[-1][1], bytes([bridge.FRAME]) + picture(20))
            self.assertLess(len(frames), 10)
            for (t1, _), (t2, _) in zip(frames, frames[1:]):
                self.assertGreaterEqual(t2 - t1, bridge.SEND_EVERY * 0.9)
        finally:
            task.cancel()
            with contextlib.suppress(asyncio.CancelledError):
                await task

    async def test_off_state_flushes_deferred_frame(self):
        emu = bridge.Emulator()
        emu.state = "running"
        emu.frame = picture(1)
        ws = _FakeWS()
        session = bridge.Session(emu, seconds=30)
        task = asyncio.create_task(session._send(ws, time.monotonic() + 30))
        try:
            await self._wait_for(ws, lambda m: m == bytes([bridge.FRAME]) + picture(1))
            emu.frame = picture(2)
            emu.changed.set()
            await asyncio.sleep(0.005)
            frames_before = [m for _, m in ws.sent if isinstance(m, bytes)]
            self.assertEqual(len(frames_before), 1)
            t0 = time.monotonic()
            emu._set_state("off")
            await asyncio.wait_for(task, 1.0)
            elapsed = time.monotonic() - t0
            self.assertLess(elapsed, bridge.SEND_EVERY * 0.7)
            self.assertEqual(ws.closed, (1000, "off"))
            messages = [m for _, m in ws.sent]
            self.assertIn(json.dumps({"t": "state", "state": "off"}), messages)
            self.assertIn(bytes([bridge.FRAME]) + picture(2), messages)
        finally:
            if not task.done():
                task.cancel()
                with contextlib.suppress(asyncio.CancelledError):
                    await task

    async def test_backlight_not_delayed_during_frame_cooldown(self):
        emu = bridge.Emulator()
        emu.state = "running"
        emu.backlight = 200
        emu.frame = picture(1)
        ws = _FakeWS()
        session = bridge.Session(emu, seconds=30)
        task = asyncio.create_task(session._send(ws, time.monotonic() + 30))
        try:
            await self._wait_for(ws, lambda m: m == bytes([bridge.FRAME]) + picture(1))
            t0 = time.monotonic()
            emu.frame = picture(2)
            emu.backlight = 100
            emu.changed.set()
            t_bl, _ = await self._wait_for(
                ws, lambda m: m == json.dumps({"t": "backlight", "v": 100})
            )
            self.assertLess(t_bl - t0, bridge.SEND_EVERY * 0.5)
            t_frame2, _ = await self._wait_for(
                ws, lambda m: m == bytes([bridge.FRAME]) + picture(2)
            )
            self.assertGreaterEqual(t_frame2 - t0, bridge.SEND_EVERY * 0.85)
        finally:
            task.cancel()
            with contextlib.suppress(asyncio.CancelledError):
                await task


class TimeIsUp(BridgeCase):
    seconds = "2"

    async def test_end(self):
        async with connect(self.url()) as ws:
            got = await self.messages(
                ws,
                lambda m: m
                == json.dumps({"t": "state", "state": "ended", "reason": "time"}),
            )
            self.assertTrue(got)
            with self.assertRaises(ConnectionClosed):
                await asyncio.wait_for(ws.recv(), 5)


class ColdBoot(BridgeCase):
    snapshot = False

    async def test_run_without_snapshot(self):
        async with connect(self.url()) as ws:
            await self.messages(ws, lambda m: isinstance(m, bytes))
        first = self.log.read_text().splitlines()[0]
        self.assertEqual(
            first, "-d demo run -f /nonexistent.tgz --headless --detach --audio none"
        )


if __name__ == "__main__":
    unittest.main()
