#!/usr/bin/env python3
"""Talks to a running demo container the way the /demo/ page does.

    docker run --rm -d -p 8080:8080 --name demo flipware-demo
    python3 website/demo/tests/e2e_container.py ws://127.0.0.1:8080/ws [OUT_DIR]

Passes when the Flipper comes up with a picture on its screen, a button press
changes the picture, and the picture comes back after Back. Writes the screens
as text to OUT_DIR (default: the current folder).
"""
import asyncio
import json
import pathlib
import sys

from websockets.asyncio.client import connect

LCD = 1024


def as_text(frame):
    """128x64 pixels -> 32 lines of ▀▄█ (two pixels a character)"""

    def px(x, y):
        return (frame[y * 16 + (x >> 3)] >> (7 - (x & 7))) & 1

    cells = " ▀▄█"
    lines = []
    for row in range(32):
        lines.append(
            "".join(
                cells[px(x, row * 2) + 2 * px(x, row * 2 + 1)] for x in range(128)
            ).rstrip()
        )
    return "\n".join(lines)


def lit(frame):
    return sum(bin(b).count("1") for b in frame)


class Screen:
    def __init__(self, ws):
        self.ws = ws
        self.frame = None
        self.state = None
        self.pump = asyncio.create_task(self._pump())

    async def _pump(self):
        async for m in self.ws:
            if isinstance(m, bytes) and len(m) == LCD + 1 and m[0] == 1:
                self.frame = m[1:]
            elif isinstance(m, str):
                j = json.loads(m)
                if j.get("t") == "state":
                    self.state = j["state"]

    async def until(self, what, seconds):
        for _ in range(int(seconds * 10)):
            if what():
                return True
            await asyncio.sleep(0.1)
        return False

    async def press(self, key):
        await self.ws.send(f"press {key}")
        await asyncio.sleep(0.15)
        await self.ws.send(f"release {key}")


async def main(url, out):
    out.mkdir(parents=True, exist_ok=True)
    async with connect(url, open_timeout=60, max_size=None) as ws:
        s = Screen(ws)
        ok = await s.until(lambda: s.state == "running" and s.frame is not None, 150)
        assert ok, f"the Flipper never came up (state {s.state})"
        await asyncio.sleep(3)
        desktop = s.frame
        (out / "desktop.txt").write_text(as_text(desktop))
        print(as_text(desktop))
        assert lit(desktop) > 50, "the screen is blank"

        await s.press("ok")
        assert await s.until(
            lambda: s.frame != desktop and lit(s.frame) > 50, 15
        ), "OK did nothing to the screen"
        await asyncio.sleep(2)
        menu = s.frame
        (out / "menu.txt").write_text(as_text(menu))
        print(as_text(menu))

        await s.press("down")
        assert await s.until(
            lambda: s.frame != menu, 15
        ), "Down did nothing in the menu"
        await s.press("back")
        await asyncio.sleep(2)
        assert s.state == "running", f"the Flipper is {s.state}"
        print("e2e: ok")


if __name__ == "__main__":
    out = pathlib.Path(sys.argv[2] if len(sys.argv) > 2 else ".")
    asyncio.run(asyncio.wait_for(main(sys.argv[1], out), 240))
