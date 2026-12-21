#!/usr/bin/env python3
"""Flipware web demo: the server inside the container.

It starts one FlipperEmu device (Flipware's firmware, from a snapshot of its
desktop when the image has one), joins the device's front-panel link
(FlipperEmu docs/PANEL_LINK.md) and passes it on to one browser over a
WebSocket:

    emulator -> browser   binary: 0x01 + 1024 bytes, the 128x64 LCD, 16 bytes a
                          row, the leftmost pixel in a byte's top bit, 1 = dark
                          text (JSON): {"t": "state", "state": ...},
                          {"t": "backlight", "v": 0-255}, {"t": "time", "left": s}
    browser -> emulator   text: "press ok" / "release ok" (up down left right
                          ok back)

One browser at a time, SESSION_SECONDS of it, then the emulator is stopped and
this process exits (the Worker's Durable Object lets the container sleep).
Only the six buttons get through: no CLI, no files, no USB.

Settings, all from the environment:
    PORT              8080
    FLIPPEREMU_HOME   /opt/flipperemu
    DEMO_DEVICE       demo      (name of the FlipperEmu device)
    DEMO_FIRMWARE     /opt/demo/firmware.tgz   (used when there is no snapshot)
    DEMO_SNAPSHOT     demo      (name of the snapshot of the booted desktop)
    SESSION_SECONDS   180       (from the browser's connecting)
    IDLE_SECONDS      45        (nobody connects: give up)
"""
import asyncio
import contextlib
import json
import os
import pathlib
import sys
import time
from http import HTTPStatus

from websockets.asyncio.server import serve
from websockets.exceptions import ConnectionClosed

KEYS = ("up", "down", "left", "right", "ok", "back")
LCD_BYTES = 128 * 64 // 8
FRAME = 0x01
MAX_MESSAGE = 32  # bytes of a browser's message
MAX_RATE = 40  # messages a second, a flood is dropped
SEND_EVERY = 0.05  # s: at most 20 pictures a second, the latest one
PANEL_WAIT = 90  # s for the emulator's panel socket to appear

HOME = pathlib.Path(os.environ.get("FLIPPEREMU_HOME", "/opt/flipperemu"))
DEVICE = os.environ.get("DEMO_DEVICE", "demo")
FIRMWARE = os.environ.get("DEMO_FIRMWARE", "/opt/demo/firmware.tgz")
SNAPSHOT = os.environ.get("DEMO_SNAPSHOT", "demo")
SESSION_SECONDS = float(os.environ.get("SESSION_SECONDS", "180"))
IDLE_SECONDS = float(os.environ.get("IDLE_SECONDS", "45"))
PORT = int(os.environ.get("PORT", "8080"))


def parse_input(text):
    """A browser's message -> (verb, key), or None for anything else"""
    if not isinstance(text, str) or len(text) > MAX_MESSAGE:
        return None
    parts = text.split()
    if len(parts) != 2 or parts[0] not in ("press", "release") or parts[1] not in KEYS:
        return None
    return parts[0], parts[1]


def parse_panel_line(line):
    """One line of the panel link -> ("lcd", bytes) / ("backlight", 0-255) /
    ("power", False) / ("halted", None), or None for the rest"""
    line = line.strip()
    if line.startswith("lcd "):
        try:
            frame = bytes.fromhex(line[4:])
        except ValueError:
            return None
        return ("lcd", frame) if len(frame) == LCD_BYTES else None
    if line.startswith("backlight "):
        try:
            return "backlight", max(0, min(255, int(line.split()[1])))
        except (ValueError, IndexError):
            return None
    if line == "power 0":
        return "power", False
    if line.startswith("halted"):
        return "halted", None
    return None


class RateLimit:
    def __init__(self, per_second=MAX_RATE):
        self.per_second = per_second
        self.window = 0
        self.count = 0

    def allow(self, now=None):
        second = int(time.monotonic() if now is None else now)
        if second != self.window:
            self.window, self.count = second, 0
        self.count += 1
        return self.count <= self.per_second


class Emulator:
    """The FlipperEmu device and its panel link"""

    def __init__(self):
        self.reader = self.writer = None
        self.frame = None  # the latest LCD picture
        self.backlight = 255
        self.state = "starting"  # starting running off halted failed
        self.changed = asyncio.Event()
        self.held = set()
        self._task = None

    def _launcher(self, *args):
        return asyncio.create_subprocess_exec(
            str(HOME / "flipperemu"),
            "-d",
            DEVICE,
            *args,
            stdout=asyncio.subprocess.PIPE,
            stderr=asyncio.subprocess.STDOUT,
            cwd=str(HOME),
        )

    async def _run(self, *args, timeout=240):
        proc = await self._launcher(*args)
        try:
            out, _ = await asyncio.wait_for(proc.communicate(), timeout)
        except asyncio.TimeoutError:
            proc.kill()
            raise RuntimeError(f"flipperemu {args[0]}: no answer in {timeout} s")
        text = out.decode(errors="replace")
        if proc.returncode != 0:
            raise RuntimeError(f"flipperemu {' '.join(args)} failed: {text[-400:]}")
        return text

    async def start(self):
        try:
            snaps = HOME / "devices" / DEVICE / "snapshots" / SNAPSHOT
            if snaps.exists():
                await self._run(
                    "snapshot",
                    "load",
                    SNAPSHOT,
                    "--headless",
                    "--detach",
                    "--audio",
                    "none",
                )
            else:
                print("no snapshot: booting the firmware from cold", flush=True)
                await self._run(
                    "run", "-f", FIRMWARE, "--headless", "--detach", "--audio", "none"
                )
            await self._connect()
        except Exception as e:  # noqa: BLE001
            print(f"emulator did not start: {e}", flush=True)
            self._set_state("failed")
            return
        self._set_state("running")
        self._task = asyncio.create_task(self._read())

    async def _connect(self):
        path = HOME / "devices" / DEVICE / "panel.sock"
        end = time.monotonic() + PANEL_WAIT
        while True:
            try:
                self.reader, self.writer = await asyncio.open_unix_connection(
                    str(path), limit=1 << 20
                )
                break
            except OSError:
                if time.monotonic() > end:
                    raise
                await asyncio.sleep(0.25)
        self.writer.write(b"hello flipware-web-demo\n")
        await self.writer.drain()

    async def _read(self):
        try:
            while True:
                line = await self.reader.readline()
                if not line:
                    break
                got = parse_panel_line(line.decode(errors="replace"))
                if got is None:
                    continue
                kind, value = got
                if kind == "lcd":
                    self.frame = value
                elif kind == "backlight":
                    self.backlight = value
                elif kind == "power":
                    self._set_state("off")
                elif kind == "halted":
                    self._set_state("halted")
                self.changed.set()
        except (OSError, asyncio.IncompleteReadError, ValueError):
            pass
        if self.state in ("running", "halted"):
            self._set_state("off")

    def _set_state(self, state):
        self.state = state
        self.changed.set()

    async def send(self, verb, key):
        if self.writer is None or self.state != "running":
            return
        if verb == "press":
            self.held.add(key)
        else:
            self.held.discard(key)
        self.writer.write(f"{verb} {key}\n".encode())
        with contextlib.suppress(OSError, ConnectionError):
            await self.writer.drain()

    async def release_all(self):
        for key in sorted(self.held):
            await self.send("release", key)
        self.held.clear()

    async def stop(self):
        if self._task:
            self._task.cancel()
        if self.writer:
            self.writer.close()
        with contextlib.suppress(Exception):
            await self._run("stop", timeout=30)


class Session:
    """The one browser that may use this container"""

    def __init__(self, emulator, seconds=SESSION_SECONDS):
        self.emulator = emulator
        self.seconds = seconds
        self.taken = False
        self.finished = asyncio.Event()

    async def handle(self, ws):
        if self.taken:
            await ws.close(1013, "busy")
            return
        self.taken = True
        deadline = time.monotonic() + self.seconds
        sender = asyncio.create_task(self._send(ws, deadline))
        limit = RateLimit()
        try:
            async for message in ws:
                if not limit.allow():
                    continue
                parsed = parse_input(message)
                if parsed:
                    await self.emulator.send(*parsed)
        except ConnectionClosed:
            pass
        finally:
            sender.cancel()
            await self.emulator.release_all()
            self.finished.set()

    async def _send(self, ws, deadline):
        emu = self.emulator
        sent_state = sent_backlight = sent_frame = None
        last_second = None
        last_frame_sent = None
        try:
            while True:
                emu.changed.clear()
                now = time.monotonic()
                if emu.state == "starting":
                    # the boot is not the visitor's time
                    deadline = now + self.seconds
                left = deadline - now
                if left <= 0:
                    await ws.send(
                        json.dumps({"t": "state", "state": "ended", "reason": "time"})
                    )
                    await ws.close(1000, "time is up")
                    return
                if emu.state != sent_state:
                    sent_state = emu.state
                    await ws.send(json.dumps({"t": "state", "state": sent_state}))
                if emu.backlight != sent_backlight:
                    sent_backlight = emu.backlight
                    await ws.send(json.dumps({"t": "backlight", "v": sent_backlight}))
                terminal = sent_state in ("failed", "off")
                frame_pending = False
                if emu.frame is not None and emu.frame != sent_frame:
                    now = time.monotonic()
                    elapsed = None if last_frame_sent is None else now - last_frame_sent
                    if terminal or elapsed is None or elapsed >= SEND_EVERY:
                        sent_frame = emu.frame
                        last_frame_sent = now
                        await ws.send(bytes([FRAME]) + sent_frame)
                    else:
                        frame_pending = True
                if terminal:
                    # the last picture went out; the emulator has nothing more
                    await ws.close(1000, sent_state)
                    return
                if int(left) != last_second:
                    last_second = int(left)
                    await ws.send(json.dumps({"t": "time", "left": last_second}))
                now = time.monotonic()
                wait = min(0.25, max(0.0, deadline - now))
                if frame_pending:
                    remaining = max(0.0, SEND_EVERY - (now - last_frame_sent))
                    wait = min(wait, remaining)
                if wait > 0:
                    with contextlib.suppress(asyncio.TimeoutError):
                        await asyncio.wait_for(emu.changed.wait(), wait)
        except ConnectionClosed:
            return


async def health(connection, request):
    if request.path in ("/healthz", "/ping"):
        return connection.respond(HTTPStatus.OK, "ok\n")
    if request.path != "/ws":
        return connection.respond(HTTPStatus.NOT_FOUND, "not found\n")
    return None


async def main():
    emulator = Emulator()
    session = Session(emulator)
    # The emulator boots while the page connects.
    boot = asyncio.create_task(emulator.start())
    async with serve(
        session.handle,
        "0.0.0.0",
        PORT,
        process_request=health,
        max_size=MAX_MESSAGE * 4,
        ping_interval=20,
    ) as server:
        print(f"demo bridge on :{PORT}", flush=True)
        try:
            # Nobody comes, or the browser has gone: the end of this container.
            await asyncio.wait_for(_wait_taken(session), IDLE_SECONDS)
        except asyncio.TimeoutError:
            print("no visitor: stopping", flush=True)
        else:
            await session.finished.wait()
            print("visitor gone: stopping", flush=True)
        server.close()
    boot.cancel()
    await emulator.stop()
    return 0


async def _wait_taken(session):
    while not session.taken:
        await asyncio.sleep(0.2)


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))
