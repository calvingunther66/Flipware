"""Tests for scripts/vgm_display.py: the stream decoder, the messages it sends,
finding the port, and the commands without a window, against a VGM that is
modelled here (no pyserial, no hardware)."""

import contextlib
import importlib.util
import io
import pathlib
import random
import struct
import sys
import tempfile
import types
import unittest
import zlib

ROOT = pathlib.Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location(
    "vgm_display", ROOT / "scripts" / "vgm_display.py"
)
vd = importlib.util.module_from_spec(spec)
spec.loader.exec_module(vd)

PALETTE = [(0, 0, 0), (255, 130, 0), (1, 2, 3)]


def hello(width=320, height=240, palette=PALETTE, trailer=b""):
    colours = b"".join(bytes(c) for c in palette)
    return vd.message(
        vd.MSG_HELLO,
        struct.pack("<HHH", width, height, len(palette)) + colours + trailer,
    )


def row(y, *runs):
    return vd.message(
        vd.MSG_ROW, struct.pack("<H", y) + b"".join(bytes(r) for r in runs)
    )


def frame(seq=0):
    return vd.message(vd.MSG_FRAME, struct.pack("<H", seq))


def png_pixels(data):
    """(width, height, rows of RGB bytes) of a PNG without filters"""
    at, idat, size = 8, b"", None
    while at < len(data):
        length = struct.unpack_from(">I", data, at)[0]
        kind, body = data[at + 4 : at + 8], data[at + 8 : at + 8 + length]
        assert (
            zlib.crc32(kind + body)
            == struct.unpack_from(">I", data, at + 8 + length)[0]
        )
        if kind == b"IHDR":
            size = struct.unpack_from(">II", body)
        elif kind == b"IDAT":
            idat += body
        at += 12 + length
    raw, stride = zlib.decompress(idat), size[0] * 3 + 1
    rows = [raw[i : i + stride] for i in range(0, len(raw), stride)]
    assert all(r[0] == 0 for r in rows)
    return size[0], size[1], [r[1:] for r in rows]


class FakeVgm:
    """A port with a VGM behind it: 32x4, whose second row says what was typed"""

    def __init__(self, name, display=True, caps=vd.CAP_TEXT | vd.CAP_BUTTONS):
        self.name, self.display, self.caps = name, display, caps
        self.out, self.received, self.closed = bytearray(), [], False
        self.parser = bytearray()

    @property
    def in_waiting(self):
        return len(self.out)

    def read(self, size):
        data = bytes(self.out[:size])
        del self.out[:size]
        return data

    def write(self, data):
        self.parser += data
        while len(self.parser) >= 5:
            assert self.parser[:2] == vd.MAGIC
            kind, size = struct.unpack_from("<BH", self.parser, 2)
            assert 5 + size <= 64, "longer than the firmware's receive buffer"
            self.message(kind, bytes(self.parser[5 : 5 + size]))
            del self.parser[: 5 + size]

    def message(self, kind, payload):
        if not self.display:
            self.out += b"\r\n>: unknown command\r\n"
            return
        self.received.append((kind, payload))
        if kind == vd.MSG_REFRESH:
            self.out += hello(32, 4, trailer=struct.pack("<BH", 1, self.caps))
            self.out += b"".join(row(y, (32, 1)) for y in range(4))
        self.out += (
            row(1, (len(self.received), 2), (32 - len(self.received), 0)) + frame()
        )

    def close(self):
        self.closed = True

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()


def port_info(device, interface=None, hwid="", vid=vd.VGM_VID, pid=vd.VGM_PID):
    return types.SimpleNamespace(
        device=device, interface=interface, hwid=hwid, vid=vid, pid=pid
    )


@contextlib.contextmanager
def fake_serial(infos, ports):
    """pyserial with these ports"""

    def open_url(device, **_):
        port = ports.get(device)
        if port is None:
            raise OSError(13, "Permission denied")
        return port

    tools = types.SimpleNamespace(
        list_ports=types.SimpleNamespace(comports=lambda: infos)
    )
    fake = types.SimpleNamespace(tools=tools, serial_for_url=open_url)
    real, vd.import_serial = vd.import_serial, lambda: fake
    try:
        yield
    finally:
        vd.import_serial = real


class Decoder(unittest.TestCase):
    def test_stream_in_pieces_of_any_size(self):
        stream = (
            b"boot log \xa5" + hello(8, 2) + row(0, (3, 1), (5, 2)) + b"\xa5junk\x5a"
        )
        stream += row(1, (8, 2)) + frame(7)
        rng = random.Random(1)
        for _ in range(200):
            screen, at, frames = vd.Screen(), 0, 0
            while at < len(stream):
                size = rng.randint(1, 9)
                frames += screen.feed(stream[at : at + size])
                at += size
            self.assertEqual(frames, 1)
            self.assertEqual((screen.width, screen.height, screen.frames), (8, 2, 1))
            self.assertEqual(
                screen.row_rgb(0), bytes(PALETTE[1]) * 3 + bytes(PALETTE[2]) * 5
            )
            self.assertEqual(screen.row_rgb(1), bytes(PALETTE[2]) * 8)

    def test_bad_messages_are_harmless(self):
        screen = vd.Screen()
        screen.feed(row(0, (8, 1)) + frame())  # before HELLO
        self.assertEqual(screen.frames, 0)
        screen.feed(vd.message(vd.MSG_HELLO, b"\x08\0\x02\0\xff\0"))  # palette missing
        screen.feed(hello(0, 5) + hello(5000, 5))
        self.assertEqual(screen.width, 0)
        screen.feed(hello(8, 2))
        screen.feed(
            row(9, (8, 1)) + row(0, (200, 1), (200, 2)) + row(1, (0, 1), (2, 250))
        )
        self.assertEqual(screen.row_rgb(0), bytes(PALETTE[1]) * 8)
        self.assertEqual(screen.row_rgb(1), bytes(24))
        # a length that no message has: skipped, and the next one is found
        screen.feed(vd.MAGIC + b"\x02\xff\xff" + frame())
        self.assertEqual(screen.frames, 1)
        rng = random.Random(2)
        for _ in range(300):
            screen.feed(
                bytes(rng.choice((0xA5, 0x5A, 1, 2, 3, 0, 9)) for _ in range(50))
            )

    def test_unknown_types_are_skipped(self):
        screen = vd.Screen()
        screen.feed(hello(8, 2) + vd.message(0x20, b"wave" * 100) + frame())
        self.assertEqual((screen.frames, screen.unknown), (1, {0x20: 1}))

    def test_hello_trailer(self):
        screen = vd.Screen()
        screen.feed(hello())
        self.assertEqual((screen.version, screen.caps), (0, 0))  # firmware without one
        screen.feed(hello(trailer=struct.pack("<BH", 1, 3)))
        self.assertEqual((screen.version, screen.caps), (1, 3))

    def test_a_palette_change_keeps_the_picture(self):
        screen = vd.Screen()
        screen.feed(hello(8, 2) + row(0, (8, 1)) + frame())
        screen.dirty = set()
        screen.feed(hello(8, 2, [(0, 0, 0), (9, 9, 9)]))
        self.assertEqual(screen.row_rgb(0), b"\x09" * 24)
        self.assertEqual(screen.dirty, {0, 1})

    def test_pictures(self):
        screen = vd.Screen()
        screen.feed(hello(8, 2) + row(0, (3, 1), (5, 2)) + row(1, (8, 1)) + frame())
        width, height, rows = png_pixels(screen.png(3))
        self.assertEqual((width, height), (24, 6))
        self.assertEqual(rows[2], bytes(PALETTE[1]) * 9 + bytes(PALETTE[2]) * 15)
        self.assertEqual(rows[3], bytes(PALETTE[1]) * 24)
        ppm = screen.ppm(1, 2, 2)
        self.assertEqual(ppm, b"P6 16 2 255\n" + bytes(PALETTE[1]) * 32)


class Encoder(unittest.TestCase):
    def test_messages(self):
        self.assertEqual(vd.refresh(), bytes.fromhex("a55a100000"))
        self.assertEqual(vd.key("enter"), bytes.fromhex("a55a1102000500"))
        self.assertEqual(vd.key("esc", True), bytes.fromhex("a55a1102000601"))
        self.assertEqual(vd.click(300, 5, 2), bytes.fromhex("a55a1205002c01050002"))
        self.assertEqual(vd.wheel(-1), bytes.fromhex("a55a130100ff"))
        self.assertEqual(vd.wheel(-500), bytes.fromhex("a55a13010081"))

    def test_text_is_split_for_the_firmwares_buffer(self):
        parts = vd.text_messages("a" * 130 + "\n\u00e9~")
        self.assertEqual([len(p) for p in parts], [64, 64, 5 + 13])
        self.assertEqual(b"".join(p[5:] for p in parts), b"a" * 130 + b"~")

    def test_keyboard(self):
        shift, control = vd.SHIFT, vd.CONTROL
        cases = [
            (("Up", "", 0), vd.key("up")),
            (("Return", "\r", 0), vd.key("enter")),
            (("Return", "\r", shift), vd.key("enter", True)),
            (("BackSpace", "\b", 0), vd.key("backspace")),
            (("Tab", "\t", 0), vd.key("tab")),
            (("Tab", "\t", shift), vd.key("shift-tab")),
            (("ISO_Left_Tab", "", shift), vd.key("shift-tab")),
            (("a", "a", 0), vd.message(vd.MSG_TEXT, b"a")),
            (("A", "A", shift), vd.message(vd.MSG_TEXT, b"A")),
            (("space", " ", 0), vd.message(vd.MSG_TEXT, b" ")),
            (("c", "\x03", control), None),
            (("Shift_L", "", 0), None),
            (("eacute", "\u00e9", 0), None),
        ]
        for (keysym, char, state), want in cases:
            with self.subTest(keysym=keysym, state=state):
                self.assertEqual(vd.key_event(keysym, char, state, vd.CAP_TEXT), want)
        # firmware that cannot take text is sent none
        self.assertIsNone(vd.key_event("a", "a", 0, 0))

    def test_actions(self):
        self.assertEqual(vd.parse_action("key:shift-tab"), [vd.key("shift-tab")])
        self.assertEqual(vd.parse_action("long:enter"), [vd.key("enter", True)])
        self.assertEqual(vd.parse_action("click:1,2"), [vd.click(1, 2)])
        self.assertEqual(vd.parse_action("click:1,2,right"), [vd.click(1, 2, 2)])
        self.assertEqual(vd.parse_action("text:a:b"), vd.text_messages("a:b"))
        for bad in (
            "key:f1",
            "click:1",
            "click:1,2,none",
            "click:-1,2",
            "wheel:x",
            "text:",
            "?",
        ):
            with self.subTest(bad=bad), self.assertRaises(
                vd.argparse.ArgumentTypeError
            ):
                vd.parse_action(bad)


class Ports(unittest.TestCase):
    def test_the_systems_hints_go_first(self):
        linux = [
            port_info("/dev/ttyACM1", "VGM Display"),
            port_info("/dev/ttyACM2", "VGM CLI"),
        ]
        windows = [
            port_info("COM7", hwid="USB VID:PID=2E8A:000B MI_00"),
            port_info("COM5", hwid="USB VID:PID=2E8A:000B MI_03"),
        ]
        other = port_info("/dev/ttyACM0", vid=0x0483, pid=0x5740)
        self.assertEqual(vd.list_vgm_ports([*linux, other])[0].device, "/dev/ttyACM1")
        self.assertEqual(vd.list_vgm_ports([*windows, other])[0].device, "COM5")
        self.assertEqual(len(vd.list_vgm_ports([*windows, other])), 2)

    def test_ports_without_hints_are_asked(self):
        infos = [port_info("/dev/cu.usbmodem11"), port_info("/dev/cu.usbmodem14")]
        cli, display = FakeVgm("cli", display=False), FakeVgm("display")
        with fake_serial(infos, {infos[0].device: display, infos[1].device: cli}):
            port, screen = vd.find_display(patience=0.05)
        self.assertIs(port, display)
        self.assertTrue(cli.closed)
        self.assertEqual(screen.width, 32)

    def test_errors_say_what_to_do(self):
        with fake_serial([], {}), self.assertRaisesRegex(
            vd.ViewerError, "plug its own USB-C"
        ):
            vd.find_display()
        info = port_info("/dev/ttyACM0", "VGM Display")
        with fake_serial([info], {}), self.assertRaisesRegex(
            vd.ViewerError, "cannot open"
        ):
            vd.find_display()
        cli = FakeVgm("cli", display=False)
        with fake_serial([info], {info.device: cli}):
            with self.assertRaisesRegex(vd.ViewerError, "does not answer"):
                vd.find_display(patience=0.05)


class Commands(unittest.TestCase):
    def run_main(self, *argv, vgm=None):
        infos = [port_info("vgm0", "VGM Display")] if vgm else []
        out, err = io.StringIO(), io.StringIO()
        with fake_serial(infos, {"vgm0": vgm} if vgm else {}):
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                status = vd.main([*argv, "--wait", "0.01"])
        return status, out.getvalue(), err.getvalue()

    def test_send_and_screenshot(self):
        vgm = FakeVgm("vgm0")
        with tempfile.TemporaryDirectory() as folder:
            picture = pathlib.Path(folder) / "vgm.png"
            status, out, err = self.run_main(
                "--send",
                "key:tab",
                "--send",
                "text:hi",
                "--screenshot",
                str(picture),
                vgm=vgm,
            )
            self.assertEqual((status, err), (0, ""), out)
            width, height, rows = png_pixels(picture.read_bytes())
        self.assertEqual((width, height), (32, 4))
        # REFRESH, the key and the text were seen before the picture was taken
        self.assertEqual(rows[1][:12], bytes(PALETTE[2]) * 3 + bytes(PALETTE[0]))
        self.assertEqual(
            vgm.received,
            [(vd.MSG_REFRESH, b""), (vd.MSG_KEY, b"\7\0"), (vd.MSG_TEXT, b"hi")],
        )
        self.assertTrue(vgm.closed)

    def test_list_and_no_vgm(self):
        self.assertEqual(
            self.run_main("--list", vgm=FakeVgm("x"))[1], "vgm0\tdisplay\n"
        )
        status, _, err = self.run_main("--screenshot", "never.png")
        self.assertEqual(status, 1)
        self.assertIn("no Video Game Module found", err)


if __name__ == "__main__":
    sys.exit(unittest.main())
