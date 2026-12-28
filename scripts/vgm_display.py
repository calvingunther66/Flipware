#!/usr/bin/env python3
"""Show and drive the Video Game Module desktop from a computer.

Plug the VGM's own USB-C port into the computer and run

    python3 scripts/vgm_display.py

The window shows the 320x240 desktop that Flipware's VGM firmware draws, and
passes the keyboard and the mouse back to it. Works on Linux, macOS and
Windows with Python 3.9 or newer, pyserial (`pip install pyserial`) and, for
the window, Tkinter, which comes with Python on Windows and macOS (on Debian and
Ubuntu: `sudo apt install python3-tk`).

Without a window, for scripts and checks:

    vgm_display.py --list
    vgm_display.py --screenshot desktop.png
    vgm_display.py --send key:tab --send key:down --send key:enter --screenshot after.png
    vgm_display.py --send click:40,60 --send text:hello --send wheel:1

The protocol is described in documentation/VgmUsbDisplay.md.
"""

import argparse
import queue
import struct
import sys
import threading
import time
import zlib

VGM_VID = 0x2E8A
VGM_PID = 0x000B
DISPLAY_INTERFACE = "VGM Display"

MAGIC = b"\xa5\x5a"
HEADER_LEN = 5
MAX_PAYLOAD = 4096

MSG_HELLO = 0x01
MSG_ROW = 0x02
MSG_FRAME = 0x03
MSG_REFRESH = 0x10
MSG_KEY = 0x11
MSG_CLICK = 0x12
MSG_WHEEL = 0x13
MSG_TEXT = 0x14

CAP_TEXT = 1 << 0
CAP_BUTTONS = 1 << 1

# The firmware receives messages in a 64-byte buffer, header included
TEXT_MAX = 59

KEYS = {
    "up": 1,
    "down": 2,
    "left": 3,
    "right": 4,
    "enter": 5,
    "esc": 6,
    "tab": 7,
    "backspace": 8,
    "shift-tab": 9,
}
BUTTONS = {"left": 0, "middle": 1, "right": 2}


class ViewerError(Exception):
    """Something the user has to fix, said in one line"""


# ---- protocol ---------------------------------------------------------------


def message(kind: int, payload: bytes = b"") -> bytes:
    return MAGIC + struct.pack("<BH", kind, len(payload)) + payload


def refresh() -> bytes:
    return message(MSG_REFRESH)


def key(name: str, long_press: bool = False) -> bytes:
    return message(MSG_KEY, bytes([KEYS[name], 1 if long_press else 0]))


def click(x: int, y: int, button: int = 0) -> bytes:
    return message(MSG_CLICK, struct.pack("<HHB", x, y, button))


def wheel(delta: int) -> bytes:
    return message(MSG_WHEEL, struct.pack("<b", max(-127, min(127, delta))))


def printable(text: str) -> bytes:
    """The part of the text that the VGM takes: printable ASCII"""
    return bytes(ord(c) for c in text if " " <= c <= "~")


def text_messages(text: str) -> "list[bytes]":
    data = printable(text)
    return [
        message(MSG_TEXT, data[i : i + TEXT_MAX]) for i in range(0, len(data), TEXT_MAX)
    ]


class Screen:
    """Decodes the stream from the VGM and keeps the picture.

    A row stays as its (count, palette index) runs, so a palette change
    repaints everything and scaling costs next to nothing.
    """

    def __init__(self):
        self.width = 0
        self.height = 0
        self.palette = []
        self.version = 0
        self.caps = 0
        self.rows = []
        self.dirty = set()
        self.frames = 0
        self.unknown = {}
        self._buffer = bytearray()

    def feed(self, data: bytes) -> bool:
        """Takes bytes from the port. True when a frame was finished."""
        self._buffer += data
        finished = False
        while True:
            start = self._buffer.find(MAGIC)
            if start < 0:
                # a magic that is cut in two
                keep = 1 if self._buffer[-1:] == MAGIC[:1] else 0
                del self._buffer[: len(self._buffer) - keep]
                return finished
            if start:
                del self._buffer[:start]
            if len(self._buffer) < HEADER_LEN:
                return finished
            kind, size = struct.unpack_from("<BH", self._buffer, 2)
            if size > MAX_PAYLOAD:
                del self._buffer[: len(MAGIC)]
                continue
            if len(self._buffer) < HEADER_LEN + size:
                return finished
            payload = bytes(self._buffer[HEADER_LEN : HEADER_LEN + size])
            del self._buffer[: HEADER_LEN + size]
            finished |= self._message(kind, payload)

    def _message(self, kind: int, payload: bytes) -> bool:
        if kind == MSG_HELLO:
            self._hello(payload)
        elif kind == MSG_ROW:
            self._row(payload)
        elif kind == MSG_FRAME:
            if self.width:
                self.frames += 1
                return True
        else:
            # Newer firmware may send more than this viewer knows
            self.unknown[kind] = self.unknown.get(kind, 0) + 1
        return False

    def _hello(self, payload: bytes) -> None:
        if len(payload) < 6:
            return
        width, height, count = struct.unpack_from("<HHH", payload)
        end = 6 + 3 * count
        if not 0 < width <= 1024 or not 0 < height <= 1024 or len(payload) < end:
            return
        palette = [payload[i : i + 3] for i in range(6, end, 3)]
        self.version, self.caps = 0, 0
        if len(payload) >= end + 3:
            self.version, self.caps = struct.unpack_from("<BH", payload, end)
        if (width, height) != (self.width, self.height):
            self.width, self.height = width, height
            self.rows = [((width, 0),)] * height
        self.palette = palette
        self.dirty = set(range(height))

    def _row(self, payload: bytes) -> None:
        if not self.width or len(payload) < 2:
            return
        y = struct.unpack_from("<H", payload)[0]
        if y >= self.height:
            return
        runs, x = [], 0
        for i in range(2, len(payload) - 1, 2):
            count = min(payload[i], self.width - x)
            if count:
                runs.append((count, payload[i + 1]))
                x += count
        if x < self.width:
            runs.append((self.width - x, 0))
        self.rows[y] = tuple(runs)
        self.dirty.add(y)

    def row_rgb(self, y: int, scale: int = 1) -> bytes:
        palette, black = self.palette, b"\0\0\0"
        return b"".join(
            (palette[index] if index < len(palette) else black) * (count * scale)
            for count, index in self.rows[y]
        )

    def ppm(self, top: int, bottom: int, scale: int = 1) -> bytes:
        """Rows top to bottom (exclusive) as a binary PPM picture"""
        head = b"P6 %d %d 255\n" % (self.width * scale, (bottom - top) * scale)
        return head + b"".join(
            self.row_rgb(y, scale) * scale for y in range(top, bottom)
        )

    def png(self, scale: int = 1) -> bytes:
        def chunk(kind: bytes, data: bytes) -> bytes:
            crc = zlib.crc32(kind + data)
            return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", crc)

        raw = b"".join(
            (b"\0" + self.row_rgb(y, scale)) * scale for y in range(self.height)
        )
        head = struct.pack(
            ">IIBBBBB", self.width * scale, self.height * scale, 8, 2, 0, 0, 0
        )
        return (
            b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", head)
            + chunk(b"IDAT", zlib.compress(raw))
            + chunk(b"IEND", b"")
        )


# ---- the port ---------------------------------------------------------------


def import_serial():
    try:
        import serial
        import serial.tools.list_ports
    except ImportError:
        raise ViewerError(
            "pyserial is missing: install it with `python3 -m pip install pyserial`"
        ) from None
    return serial


def is_display(port) -> bool:
    """Whether the system says outright that this is the display's port.

    Linux gives the interface's name. Windows gives its number (MI_03),
    macOS neither, so there the ports are asked (see find_display).
    """
    if (port.interface or "") == DISPLAY_INTERFACE:
        return True
    return "MI_03" in (port.hwid or "").upper()


def list_vgm_ports(ports=None) -> list:
    """The VGM's ports, the likeliest display first"""
    if ports is None:
        ports = import_serial().tools.list_ports.comports()
    found = [p for p in ports if p.vid == VGM_VID and p.pid == VGM_PID]
    # The display is a later interface than the CLI: last name first
    found.sort(key=lambda p: p.device, reverse=True)
    found.sort(key=lambda p: not is_display(p))
    return found


def open_port(device: str):
    serial = import_serial()
    try:
        # Opening raises DTR, which is what starts the stream
        return serial.serial_for_url(
            device, baudrate=115200, timeout=0.05, write_timeout=2
        )
    except (OSError, ValueError) as error:
        hint = ""
        if sys.platform.startswith("linux") and "ermission" in str(error):
            hint = " (add yourself to the dialout group, then sign in again)"
        raise ViewerError(f"cannot open {device}: {error}{hint}") from None


def wait_hello(port, screen: Screen, seconds: float) -> bool:
    port.write(refresh())
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        screen.feed(port.read(max(1, port.in_waiting)))
        if screen.width:
            return True
    return False


def find_display(wanted: "str | None" = None, patience: float = 2.0):
    """(port, screen) of a VGM that answers as a display"""
    if wanted:
        devices = [wanted]
    else:
        devices = [p.device for p in list_vgm_ports()]
        if not devices:
            raise ViewerError(
                "no Video Game Module found: plug its own USB-C port into this "
                "computer, and check that it runs Flipware's VGM firmware"
            )
    problems = []
    for device in devices:
        try:
            port = open_port(device)
        except ViewerError as error:
            problems.append(str(error))
            continue
        screen = Screen()
        try:
            if wait_hello(port, screen, patience):
                return port, screen
            problems.append(f"{device} does not answer as a display")
        except OSError as error:
            problems.append(f"{device}: {error}")
        port.close()
    raise ViewerError("; ".join(problems))


# ---- without a window ---------------------------------------------------------


def parse_action(word: str) -> "list[bytes]":
    """--send's words -> messages"""
    kind, _, value = word.partition(":")
    try:
        if kind in ("key", "long") and value in KEYS:
            return [key(value, kind == "long")]
        if kind == "click":
            parts = value.split(",")
            button = BUTTONS[parts[2]] if len(parts) > 2 else 0
            return [click(int(parts[0]), int(parts[1]), button)]
        if kind == "wheel":
            return [wheel(int(value))]
        if kind == "text" and value:
            return text_messages(value)
    except (KeyError, IndexError, ValueError, struct.error):
        pass
    raise argparse.ArgumentTypeError(
        f"{word!r}: use key:NAME or long:NAME ({', '.join(KEYS)}), "
        "click:X,Y[,left|middle|right], wheel:N or text:WORDS"
    )


def run_for(port, screen: Screen, seconds: float) -> None:
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        screen.feed(port.read(max(1, port.in_waiting)))


def headless(args) -> int:
    port, screen = find_display(args.port)
    with port:
        run_for(port, screen, args.wait)
        for messages in args.send:
            for data in messages:
                port.write(data)
            run_for(port, screen, args.wait)
        if args.screenshot:
            if not screen.frames:
                raise ViewerError(f"{port.name} sent no whole picture")
            with open(args.screenshot, "wb") as file:
                file.write(screen.png(args.scale))
            print(
                f"{args.screenshot}: {screen.width}x{screen.height} at {args.scale}x, "
                f"{screen.frames} frames seen"
            )
    return 0


# ---- the window ---------------------------------------------------------------


class Link:
    """Owns the port on a thread of its own, and finds the VGM again after it
    was unplugged. `screen` is shared with the window: hold `lock`."""

    def __init__(self, wanted: "str | None"):
        self.wanted = wanted
        self.lock = threading.Lock()
        self.screen = Screen()
        self.status = "Looking for a Video Game Module..."
        self.connected = False
        self._outbox = queue.SimpleQueue()
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._run, daemon=True)

    def start(self) -> None:
        self._thread.start()

    def stop(self) -> None:
        self._stop.set()
        self._thread.join(timeout=3)

    def send(self, data: bytes) -> None:
        if self.connected:
            self._outbox.put(data)

    def _run(self) -> None:
        while not self._stop.is_set():
            try:
                port, screen = find_display(self.wanted)
            except (ViewerError, OSError) as error:
                self.status = str(error)
                self._stop.wait(1.0)
                continue
            while not self._outbox.empty():
                self._outbox.get()
            with self.lock:
                self.screen = screen
            self.status = f"Connected: {port.name}"
            self.connected = True
            try:
                with port:
                    self._pump(port, screen)
            except OSError:
                self.status = "The Video Game Module was unplugged"
            self.connected = False

    def _pump(self, port, screen: Screen) -> None:
        while not self._stop.is_set():
            data = port.read(max(1, port.in_waiting))
            if data:
                with self.lock:
                    screen.feed(data)
            while not self._outbox.empty():
                port.write(self._outbox.get())


# Tk's names of keys -> ours. Shift makes these a long press, except Tab.
TK_KEYS = {
    "Up": "up",
    "Down": "down",
    "Left": "left",
    "Right": "right",
    "KP_Up": "up",
    "KP_Down": "down",
    "KP_Left": "left",
    "KP_Right": "right",
    "Return": "enter",
    "KP_Enter": "enter",
    "Escape": "esc",
    "BackSpace": "backspace",
}
SHIFT, CONTROL = 0x0001, 0x0004


def key_event(keysym: str, char: str, state: int, caps: int) -> "bytes | None":
    """The message for a key of the computer's keyboard (None: it has none)"""
    if keysym in ("Tab", "ISO_Left_Tab"):
        back = keysym == "ISO_Left_Tab" or state & SHIFT
        return key("shift-tab" if back else "tab")
    if keysym in TK_KEYS:
        return key(TK_KEYS[keysym], bool(state & SHIFT))
    if state & CONTROL or not caps & CAP_TEXT or len(char) != 1 or not printable(char):
        return None
    return message(MSG_TEXT, printable(char))


class Window:
    POLL_MS = 15

    def __init__(self, tk, link: Link, scale: int):
        self.tk, self.link, self.scale = tk, link, scale
        self.root = tk.Tk()
        self.root.title("VGM desktop")
        self.root.configure(bg="black")
        self.root.resizable(False, False)
        self.picture = None
        self.shown = None
        self.size = (320, 240)
        self.label = tk.Label(self.root, bg="black", bd=0, highlightthickness=0)
        self.label.pack()
        self.status = tk.Label(self.root, anchor="w", padx=6, pady=3)
        self.status.pack(fill="x")

        self.root.bind("<Key>", self.on_key)
        self.root.bind("<Control-plus>", lambda e: self.zoom(1))
        self.root.bind("<Control-equal>", lambda e: self.zoom(1))
        self.root.bind("<Control-minus>", lambda e: self.zoom(-1))
        # The right button is 2 on macOS and 3 elsewhere
        right, middle = (
            (2, 3) if self.root.tk.call("tk", "windowingsystem") == "aqua" else (3, 2)
        )
        for number, button in ((1, "left"), (middle, "middle"), (right, "right")):
            self.label.bind(
                f"<Button-{number}>", lambda e, b=BUTTONS[button]: self.on_click(e, b)
            )
        self.root.bind(
            "<MouseWheel>", lambda e: self.on_wheel(-1 if e.delta > 0 else 1)
        )
        self.root.bind("<Button-4>", lambda e: self.on_wheel(-1))
        self.root.bind("<Button-5>", lambda e: self.on_wheel(1))

    def zoom(self, step: int) -> str:
        self.scale = max(1, min(6, self.scale + step))
        self.picture = None
        return "break"

    def on_key(self, event) -> str:
        data = key_event(event.keysym, event.char, event.state, self.link.screen.caps)
        if data:
            self.link.send(data)
        # Tab must not move the focus off the window
        return "break"

    def on_click(self, event, button: int) -> None:
        width, height = self.size
        x, y = event.x // self.scale, event.y // self.scale
        if 0 <= x < width and 0 <= y < height:
            self.link.send(click(x, y, button))

    def on_wheel(self, delta: int) -> None:
        self.link.send(wheel(delta))

    def update(self) -> None:
        with self.link.lock:
            screen = self.link.screen
            whole = self.picture is None or self.shown is not screen
            bands = []
            if screen.width and (whole or screen.dirty):
                self.size = (screen.width, screen.height)
                if whole:
                    top, bottom = 0, screen.height
                else:
                    top, bottom = min(screen.dirty), max(screen.dirty) + 1
                bands.append((top, screen.ppm(top, bottom, self.scale)))
                screen.dirty = set()
        if whole:
            width, height = self.size
            self.picture = self.tk.PhotoImage(
                width=width * self.scale, height=height * self.scale
            )
            self.label.configure(image=self.picture)
            self.shown = screen
        for top, ppm in bands:
            self.picture.tk.call(self.picture, "put", ppm, "-to", 0, top * self.scale)
        if self.status.cget("text") != self.link.status:
            self.status.configure(
                text=self.link.status, wraplength=self.size[0] * self.scale
            )
        self.root.after(self.POLL_MS, self.update)

    def run(self) -> None:
        self.update()
        self.root.mainloop()


def windowed(args) -> int:
    import_serial()
    try:
        import tkinter
    except ImportError:
        raise ViewerError(
            "Tkinter is missing (Debian and Ubuntu: sudo apt install python3-tk). "
            "--screenshot and --send work without it, and so does "
            "https://flipware-fw.dev/vgm/ in Chrome or Edge"
        ) from None
    link = Link(args.port)
    try:
        window = Window(tkinter, link, args.scale)
    except tkinter.TclError as error:
        raise ViewerError(f"cannot open a window: {error}") from None
    link.start()
    try:
        window.run()
    finally:
        link.stop()
    return 0


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(
        description="Show and drive the Video Game Module desktop over its USB-C port."
    )
    parser.add_argument(
        "-p", "--port", help="serial port of the display (default: find it)"
    )
    parser.add_argument(
        "--list", action="store_true", help="list the VGM's ports and exit"
    )
    parser.add_argument(
        "--scale",
        type=int,
        choices=range(1, 7),
        default=None,
        help="size of the picture",
    )
    parser.add_argument(
        "--screenshot", metavar="PNG", help="save the picture, without a window"
    )
    parser.add_argument(
        "--send",
        metavar="ACTION",
        action="append",
        type=parse_action,
        default=[],
        help="send key:NAME, long:NAME, click:X,Y[,BUTTON], wheel:N or text:WORDS, without a "
        "window (repeat it for several; the screenshot is taken after the last)",
    )
    parser.add_argument(
        "--wait",
        type=float,
        default=0.7,
        metavar="S",
        help="seconds to watch the screen after each --send (default: 0.7)",
    )
    args = parser.parse_args(argv)
    try:
        if args.list:
            for port in list_vgm_ports():
                print(port.device, "display" if is_display(port) else "?", sep="\t")
            return 0
        if args.screenshot or args.send:
            args.scale = args.scale or 1
            return headless(args)
        args.scale = args.scale or 2
        return windowed(args)
    except ViewerError as error:
        print(f"vgm_display: {error}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        return 130


if __name__ == "__main__":
    sys.exit(main())
