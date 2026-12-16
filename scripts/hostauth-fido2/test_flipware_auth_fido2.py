#!/usr/bin/env python3
"""Unit tests for scripts/hostauth-fido2/flipware_auth_fido2.py."""

import hashlib
import os
import stat
import struct
import sys
import tempfile
import threading
import time
import types
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import flipware_auth_fido2 as fa


def make_challenge(
    uid_hex: str, action: int = 1, epoch: int = 1, counter: int = 1
) -> tuple[bytes, str]:
    uid = bytes.fromhex(uid_hex)
    raw = (
        fa.TAG
        + bytes([action, 8])
        + uid
        + struct.pack(">II", epoch, counter)
        + os.urandom(32)
    )
    return raw, fa.b64url(raw)


def make_auth_data(flags: int = fa.FLAG_UP | fa.FLAG_UV, count: int = 1) -> bytes:
    return (
        hashlib.sha256(fa.RP_ID.encode()).digest()
        + bytes([flags])
        + struct.pack(">I", count)
    )


class TestDeviceBoundAndGrantValidation(unittest.TestCase):
    def test_rejects_backup_eligible_and_backed_up(self):
        for flag in (
            fa.FLAG_UP | fa.FLAG_BE,
            fa.FLAG_UP | fa.FLAG_BS,
            fa.FLAG_UP | fa.FLAG_BE | fa.FLAG_BS,
        ):
            with self.assertRaises(fa.Fail):
                fa.check_device_bound(flag)
            with self.assertRaises(fa.Fail):
                fa.assertion_to_response(
                    make_auth_data(flags=flag),
                    b"\x30\x06\x02\x01\x01\x02\x01\x01",
                    fa.client_data_json("abc"),
                    "abc",
                )

    def test_grant_hours_cap_and_validation(self):
        self.assertEqual(fa.validate_grant_hours(0.5), 0.5)
        self.assertEqual(fa.validate_grant_hours(2.0), 2.0)
        for bad in (0.0, -0.5, 2.01, 5.0, float("nan"), float("inf")):
            with self.assertRaises(fa.Fail):
                fa.validate_grant_hours(bad)

    def test_max_unlocks_validation(self):
        self.assertEqual(fa.validate_max_unlocks(1), 1)
        self.assertEqual(fa.validate_max_unlocks(25), 25)
        for bad in (0, -1):
            with self.assertRaises(fa.Fail):
                fa.validate_max_unlocks(bad)


class TestLinuxUdevRemediation(unittest.TestCase):
    def test_linux_missing_hid_prints_udev_remediation(self):
        fake_hid = types.SimpleNamespace(
            CtapHidDevice=types.SimpleNamespace(list_devices=lambda: iter([]))
        )
        fake_client = types.SimpleNamespace(
            ClientDataCollector=object,
            UserInteraction=object,
            Fido2Client=object,
        )
        fake_webauthn = types.SimpleNamespace(
            CollectedClientData=object,
            PublicKeyCredentialCreationOptions=object,
        )
        with mock.patch.object(
            fa.platform, "system", return_value="Linux"
        ), mock.patch.dict(
            "sys.modules",
            {
                "fido2": types.SimpleNamespace(),
                "fido2.client": fake_client,
                "fido2.webauthn": fake_webauthn,
                "fido2.hid": fake_hid,
            },
        ):
            with self.assertRaises(fa.Fail) as ctx:
                fa.make_client()
            msg = str(ctx.exception)
            self.assertIn("70-flipware-hostauth.rules", msg)
            self.assertIn("udevadm control --reload-rules", msg)


class TestWatchLoop(unittest.TestCase):
    def test_watch_detects_new_flipper_and_unlocks(self):
        unlocked_ports = []
        port_sequence = iter(
            [
                [],
                [],
                ["/dev/ttyACM0"],
                ["/dev/ttyACM0"],
                ["/dev/ttyACM0"],
                ["/dev/ttyACM0"],
                [],
                [],
                ["/dev/ttyACM0"],
                ["/dev/ttyACM0"],
            ]
        )

        def fake_ports():
            try:
                return next(port_sequence)
            except StopIteration:
                raise KeyboardInterrupt()

        def fake_unlock(port, use_grant=True):
            unlocked_ports.append((port, use_grant))
            return True

        args = types.SimpleNamespace(port=None, no_grant=False)
        with mock.patch.object(
            fa, "flipper_ports", side_effect=fake_ports
        ), mock.patch.object(
            fa, "unlock_device", side_effect=fake_unlock
        ), mock.patch.object(
            fa.time, "sleep", return_value=None
        ):
            fa.cmd_watch(args)

        # Should unlock once on initial attach, skip while staying attached, and unlock again on replug
        self.assertEqual(
            unlocked_ports, [("/dev/ttyACM0", True), ("/dev/ttyACM0", True)]
        )


class TestGrantServerIPC(unittest.TestCase):
    def _start_server(
        self, sock_path: Path, uid: str, deadline: float, max_unlocks: int, signer
    ):
        record = {"uid": uid, "uv": 1, "credential_id": "AAAA"}
        server = fa.GrantServer(
            record=record, deadline=deadline, max_unlocks=max_unlocks, signer=signer
        )
        stop_flag = [False]
        t = threading.Thread(
            target=fa._run_unix_grant_server,
            args=(server, sock_path, stop_flag),
            daemon=True,
        )
        t.start()
        end = time.monotonic() + 2.0
        while not sock_path.exists() and time.monotonic() < end:
            time.sleep(0.01)
        return server, stop_flag, t

    def test_grant_sign_max_unlocks_and_revoke(self):
        uid = "0123456789abcdef"
        with tempfile.TemporaryDirectory() as tmp:
            sock = Path(tmp) / "grant.sock"
            with mock.patch.object(fa, "store_dir", return_value=Path(tmp)):

                def fake_signer(_raw, _ch):
                    return (
                        make_auth_data(fa.FLAG_UP | fa.FLAG_UV),
                        b"\x30\x06\x02\x01\x01\x02\x01\x01",
                    )

                server, stop_flag, t = self._start_server(
                    sock,
                    uid,
                    time.monotonic() + 30.0,
                    max_unlocks=2,
                    signer=fake_signer,
                )
                try:
                    # Socket permissions must be 0600
                    mode = stat.S_IMODE(sock.stat().st_mode)
                    self.assertEqual(mode, 0o600)

                    st = fa.GrantClient.status(endpoint=sock)
                    self.assertIsNotNone(st)
                    self.assertEqual(st["uid"], uid)
                    self.assertEqual(st["unlocks_left"], 2)

                    # Wrong UID is refused without consuming unlock count
                    _, other_ch = make_challenge("fedcba9876543210")
                    kind, msg = fa.GrantClient.sign(other_ch, endpoint=sock)
                    self.assertEqual(kind, "refused")
                    self.assertIn("not-an-unlock-for-this-flipper", msg)

                    # Two valid unlocks succeed
                    for c in (1, 2):
                        _, ch = make_challenge(uid, counter=c)
                        kind, payload = fa.GrantClient.sign(ch, endpoint=sock)
                        self.assertEqual(kind, "signed")
                        self.assertEqual(len(payload[0]), 37)

                    # Third unlock hits max-unlocks cap
                    _, ch3 = make_challenge(uid, counter=3)
                    kind, msg = fa.GrantClient.sign(ch3, endpoint=sock)
                    self.assertEqual(kind, "refused")
                    self.assertIn("unlock-limit-reached", msg)

                    # Revoke shuts down cleanly and unlinks socket
                    self.assertTrue(fa.GrantClient.revoke(endpoint=sock))
                    t.join(timeout=2.0)
                    self.assertFalse(t.is_alive())
                    self.assertFalse(sock.exists())
                finally:
                    stop_flag[0] = True
                    t.join(timeout=2.0)

    def test_grant_fails_closed_when_fresh_up_required(self):
        uid = "0123456789abcdef"
        with tempfile.TemporaryDirectory() as tmp:
            sock = Path(tmp) / "grant.sock"
            with mock.patch.object(fa, "store_dir", return_value=Path(tmp)):

                def require_touch(_raw, _ch):
                    raise fa.ApprovalLost(
                        "hardware security key requires fresh physical touch"
                    )

                server, stop_flag, t = self._start_server(
                    sock,
                    uid,
                    time.monotonic() + 30.0,
                    max_unlocks=5,
                    signer=require_touch,
                )
                try:
                    _, ch = make_challenge(uid)
                    kind, msg = fa.GrantClient.sign(ch, endpoint=sock)
                    self.assertEqual(kind, "refused")
                    self.assertEqual(msg, "error approval-lost")
                    t.join(timeout=2.0)
                    self.assertFalse(t.is_alive())
                    self.assertFalse(sock.exists())
                finally:
                    stop_flag[0] = True
                    t.join(timeout=2.0)

    def test_grant_exits_cleanly_on_timeout(self):
        uid = "0123456789abcdef"
        with tempfile.TemporaryDirectory() as tmp:
            sock = Path(tmp) / "grant.sock"
            with mock.patch.object(fa, "store_dir", return_value=Path(tmp)):
                server, stop_flag, t = self._start_server(
                    sock,
                    uid,
                    time.monotonic() + 0.15,
                    max_unlocks=5,
                    signer=lambda r, c: (make_auth_data(), b"\x01"),
                )
                t.join(timeout=2.0)
                self.assertFalse(t.is_alive())
                self.assertFalse(sock.exists())


class FakeSerial:
    """In-memory serial stub matching pyserial's read(size) timeout semantics."""

    def __init__(self, timeout=0.05, on_write=None):
        self._timeout = timeout
        self._buf = bytearray()
        self._cond = threading.Condition()
        self.read_calls = 0
        self.timeout_sets = 0
        self.is_open = True
        self.dtr = False
        self._on_write = on_write

    @property
    def timeout(self):
        return self._timeout

    @timeout.setter
    def timeout(self, value):
        self.timeout_sets += 1
        self._timeout = value

    @property
    def in_waiting(self):
        with self._cond:
            return len(self._buf)

    def feed(self, data: bytes):
        with self._cond:
            self._buf.extend(data)
            self._cond.notify_all()

    def write(self, data: bytes):
        if self._on_write is not None:
            self._on_write(data)
        return len(data)

    def read(self, size=1):
        self.read_calls += 1
        deadline = None if self._timeout is None else time.monotonic() + self._timeout
        with self._cond:
            while len(self._buf) < size:
                if deadline is not None:
                    rem = deadline - time.monotonic()
                    if rem <= 0:
                        break
                    self._cond.wait(rem)
                else:
                    self._cond.wait()
            out = bytes(self._buf[:size])
            del self._buf[:size]
            return out

    def close(self):
        self.is_open = False


class TestSerialEventDrivenReads(unittest.TestCase):
    def _make_flipper(self, ser: FakeSerial) -> fa.Flipper:
        f = fa.Flipper.__new__(fa.Flipper)
        f.ser = ser
        f.buf = ""
        return f

    def test_short_reply_and_split_prompt_across_reads(self):
        ser = FakeSerial(timeout=0.05)
        f = self._make_flipper(ser)

        def writer():
            time.sleep(0.005)
            ser.feed(b"\x1b[32mhostauth-ok fp=0123456789abcdef\x1b[0m\r\n>")
            time.sleep(0.005)
            ser.feed(b": ")

        t = threading.Thread(target=writer, daemon=True)
        t.start()
        try:
            t0 = time.monotonic()
            lines = f._read_until_prompt(1.0)
            elapsed_ms = (time.monotonic() - t0) * 1000.0
        finally:
            t.join(timeout=1.0)

        self.assertEqual(lines, ["hostauth-ok fp=0123456789abcdef"])
        self.assertLess(elapsed_ms, 50.0)

    def test_delayed_prompt_returns_promptly_when_bytes_arrive(self):
        ser = FakeSerial(timeout=0.05)
        f = self._make_flipper(ser)

        def writer():
            time.sleep(0.03)
            ser.feed(b"hostauth-info v=2\r\n>: ")

        t = threading.Thread(target=writer, daemon=True)
        t.start()
        try:
            t0 = time.monotonic()
            lines = f._read_until_prompt(2.0)
            elapsed_ms = (time.monotonic() - t0) * 1000.0
        finally:
            t.join(timeout=1.0)

        self.assertEqual(lines, ["hostauth-info v=2"])
        self.assertLess(elapsed_ms, 150.0)
        self.assertLessEqual(ser.read_calls, 2)

    def test_six_command_synthetic_unlock_completes_under_50ms(self):
        ser = FakeSerial(timeout=0.05)

        def responder(data: bytes):
            cmd = data.decode().strip()
            ser.feed(f"{cmd}\r\nhostauth-ok\r\n>: ".encode())

        ser._on_write = responder
        f = self._make_flipper(ser)

        t0 = time.monotonic()
        for i in range(6):
            replies = f.command(f"hostauth step {i}", timeout=1.0)
            self.assertEqual(replies, [("ok", [], {})])
        elapsed_ms = (time.monotonic() - t0) * 1000.0

        self.assertLess(elapsed_ms, 50.0)
        self.assertEqual(ser.timeout_sets, 0)

    def test_two_second_idle_wait_limits_reads_and_timeout_reconfigures(self):
        ser = FakeSerial(timeout=0.05)
        f = self._make_flipper(ser)

        with self.assertRaises(fa.Fail):
            f._read_until_prompt(2.0)

        self.assertLessEqual(ser.read_calls, 4)
        self.assertLessEqual(ser.timeout_sets, 2)


if __name__ == "__main__":
    unittest.main()
