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


@unittest.skipIf(sys.platform == "win32", "Unix domain socket IPC tests require POSIX")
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


class TestHeadlessLinuxPrompt(unittest.TestCase):
    def _make_prompt(self):
        captured = {}

        class FakeFido2Client:
            def __init__(self, dev, client_data_collector=None, user_interaction=None):
                captured["interaction"] = user_interaction

        fake_hid = types.SimpleNamespace(
            CtapHidDevice=types.SimpleNamespace(list_devices=lambda: iter([object()]))
        )
        fake_client = types.SimpleNamespace(
            ClientDataCollector=object,
            UserInteraction=object,
            Fido2Client=FakeFido2Client,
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
            fa.make_client(interactive=True)
        return captured["interaction"]

    def test_headless_prompt_up_notifies_desktop(self):
        prompt = self._make_prompt()
        with mock.patch.object(
            fa.platform, "system", return_value="Linux"
        ), mock.patch.object(fa, "_is_tty", return_value=False), mock.patch.object(
            fa, "_notify_desktop", return_value=True
        ) as notify_mock:
            prompt.prompt_up()
        notify_mock.assert_called_once()
        self.assertIn("Touch", notify_mock.call_args[0][1])

    def test_headless_request_pin_uses_pinentry_and_unescapes_assuan(self):
        prompt = self._make_prompt()
        fake_res = types.SimpleNamespace(
            returncode=0,
            stdout="OK Pleased to meet you\nOK\nOK\nOK\nD 12%2534\nOK\nOK closing\n",
            stderr="",
        )
        with mock.patch.dict(
            os.environ, {"DISPLAY": ":0"}, clear=False
        ), mock.patch.object(fa, "_is_tty", return_value=False), mock.patch.object(
            fa.shutil,
            "which",
            side_effect=lambda name: (
                "/usr/bin/pinentry" if name == "pinentry" else None
            ),
        ), mock.patch.object(
            fa.subprocess, "run", return_value=fake_res
        ) as run_mock, mock.patch(
            "getpass.getpass", side_effect=AssertionError("getpass must not be called")
        ):
            pin = prompt.request_pin(None, fa.RP_ID)
        self.assertEqual(pin, "12%34")
        self.assertEqual(run_mock.call_args[0][0], ["/usr/bin/pinentry"])

    def test_headless_request_pin_falls_back_to_zenity(self):
        prompt = self._make_prompt()
        fake_res = types.SimpleNamespace(returncode=0, stdout="secretpin\n", stderr="")
        with mock.patch.dict(
            os.environ, {"WAYLAND_DISPLAY": "wayland-0"}, clear=False
        ), mock.patch.object(fa, "_is_tty", return_value=False), mock.patch.object(
            fa.shutil,
            "which",
            side_effect=lambda name: "/usr/bin/zenity" if name == "zenity" else None,
        ), mock.patch.object(
            fa.subprocess, "run", return_value=fake_res
        ):
            pin = prompt.request_pin(None, fa.RP_ID)
        self.assertEqual(pin, "secretpin")

    def test_headless_request_pin_fails_clearly_without_helper(self):
        prompt = self._make_prompt()
        with mock.patch.dict(
            os.environ, {"DISPLAY": ":0", "SSH_ASKPASS": ""}, clear=False
        ), mock.patch.object(fa, "_is_tty", return_value=False), mock.patch.object(
            fa.shutil, "which", return_value=None
        ), mock.patch(
            "getpass.getpass", side_effect=AssertionError("getpass must not be called")
        ):
            with self.assertRaises(fa.Fail) as ctx:
                prompt.request_pin(None, fa.RP_ID)
        self.assertIn("pinentry", str(ctx.exception))

    def test_tty_request_pin_uses_getpass(self):
        prompt = self._make_prompt()
        with mock.patch.object(fa, "_is_tty", return_value=True), mock.patch(
            "getpass.getpass", return_value="9876"
        ) as gp:
            pin = prompt.request_pin(None, fa.RP_ID)
        self.assertEqual(pin, "9876")
        gp.assert_called_once()


class TestLinuxServiceLifecycle(unittest.TestCase):
    def test_install_status_uninstall_and_missing_udev_hint(self):
        with tempfile.TemporaryDirectory() as tmp:
            xdg = Path(tmp) / "config"
            recorded = []

            def fake_run(cmd, timeout=30.0):
                recorded.append(cmd)
                if "is-active" in cmd:
                    return types.SimpleNamespace(
                        returncode=0, stdout="active\n", stderr=""
                    )
                if "MainPID" in cmd:
                    return types.SimpleNamespace(
                        returncode=0, stdout="4321\n", stderr=""
                    )
                return types.SimpleNamespace(returncode=0, stdout="", stderr="")

            args = types.SimpleNamespace(port=None, no_grant=False)
            with mock.patch.dict(
                os.environ, {"XDG_CONFIG_HOME": str(xdg)}, clear=False
            ), mock.patch.object(
                fa.platform, "system", return_value="Linux"
            ), mock.patch.object(
                fa.os, "geteuid", return_value=1000, create=True
            ), mock.patch.object(
                fa.shutil, "which", return_value="/usr/bin/systemctl"
            ), mock.patch.object(
                fa, "_run_service_cmd", side_effect=fake_run
            ), mock.patch.object(
                fa, "UDEV_RULES_PATH", Path(tmp) / "missing-udev.rules"
            ):
                self.assertEqual(fa.service_status()["state"], "not-installed")

                import io
                from contextlib import redirect_stdout

                buf = io.StringIO()
                with redirect_stdout(buf):
                    st = fa.service_install(args)
                out = buf.getvalue()

                unit = xdg / "systemd" / "user" / fa.SYSTEMD_SERVICE_NAME
                self.assertTrue(unit.exists())
                unit_text = unit.read_text(encoding="utf-8")
                self.assertIn("watch --log-file", unit_text)
                self.assertIn("UMask=0077", unit_text)
                self.assertIn("After=graphical-session.target", unit_text)

                self.assertEqual(st["state"], "active")
                self.assertEqual(st["pid"], 4321)
                self.assertFalse(st["udev_installed"])
                self.assertIn("70-flipware-hostauth.rules", out)
                self.assertIn("udevadm control --reload-rules", out)

                # Verify user-private 0700 directory and 0600 log file
                if sys.platform != "win32":
                    self.assertEqual(stat.S_IMODE(fa.store_dir().stat().st_mode), 0o700)
                    self.assertEqual(
                        stat.S_IMODE(fa.service_log_path().stat().st_mode), 0o600
                    )

                # Verify systemctl calls include daemon-reload, enable --now, restart
                self.assertIn(["systemctl", "--user", "daemon-reload"], recorded)
                self.assertIn(
                    ["systemctl", "--user", "enable", "--now", fa.SYSTEMD_SERVICE_NAME],
                    recorded,
                )
                self.assertIn(
                    ["systemctl", "--user", "restart", fa.SYSTEMD_SERVICE_NAME],
                    recorded,
                )

                fa.service_uninstall(args)
                self.assertFalse(unit.exists())
                self.assertEqual(fa.service_status()["state"], "not-installed")

    def test_linux_service_install_refuses_root(self):
        args = types.SimpleNamespace(port=None, no_grant=False)
        with mock.patch.object(
            fa.platform, "system", return_value="Linux"
        ), mock.patch.object(fa.os, "geteuid", return_value=0, create=True):
            with self.assertRaises(fa.Fail) as ctx:
                fa.service_install(args)
        self.assertIn("root", str(ctx.exception).lower())


class TestWindowsServiceLifecycle(unittest.TestCase):
    def test_task_scheduler_install_status_and_uninstall(self):
        with tempfile.TemporaryDirectory() as tmp:
            appdata = Path(tmp) / "AppData"
            recorded = []
            task_present = [False]

            def fake_run(cmd, timeout=30.0):
                recorded.append(cmd)
                if cmd[:2] == ["schtasks", "/Create"]:
                    task_present[0] = True
                    return types.SimpleNamespace(
                        returncode=0, stdout="SUCCESS\n", stderr=""
                    )
                if cmd[:2] == ["schtasks", "/Query"]:
                    if task_present[0]:
                        return types.SimpleNamespace(
                            returncode=0, stdout="Status: Running\n", stderr=""
                        )
                    return types.SimpleNamespace(
                        returncode=1, stdout="", stderr="ERROR"
                    )
                if cmd[:2] == ["schtasks", "/Delete"]:
                    task_present[0] = False
                    return types.SimpleNamespace(returncode=0, stdout="", stderr="")
                return types.SimpleNamespace(returncode=0, stdout="", stderr="")

            args = types.SimpleNamespace(port=None, no_grant=False)
            with mock.patch.dict(
                os.environ, {"APPDATA": str(appdata)}, clear=False
            ), mock.patch.object(
                fa.platform, "system", return_value="Windows"
            ), mock.patch.object(
                fa, "_run_service_cmd", side_effect=fake_run
            ):
                self.assertEqual(fa.service_status()["state"], "not-installed")
                st = fa.service_install(args)
                self.assertEqual(st["state"], "active")
                self.assertEqual(st["backend"], "windows-task-scheduler")

                launcher = fa.windows_launcher_path()
                self.assertTrue(launcher.exists())
                vbs = launcher.read_text(encoding="utf-8")
                self.assertIn("WScript.Shell", vbs)
                self.assertIn(", 0, False", vbs)
                self.assertIn("watch", vbs)

                create_cmds = [c for c in recorded if c[:2] == ["schtasks", "/Create"]]
                self.assertEqual(len(create_cmds), 1)
                self.assertIn("/SC", create_cmds[0])
                self.assertIn("ONLOGON", create_cmds[0])
                self.assertIn("/IT", create_cmds[0])
                self.assertIn("/RL", create_cmds[0])
                self.assertIn("LIMITED", create_cmds[0])

                fa.service_uninstall(args)
                self.assertFalse(launcher.exists())
                self.assertEqual(fa.service_status()["state"], "not-installed")

    def test_windows_falls_back_to_startup_folder_when_schtasks_restricted(self):
        with tempfile.TemporaryDirectory() as tmp:
            appdata = Path(tmp) / "AppData"

            def fake_run(cmd, timeout=30.0):
                if cmd[:2] in (["schtasks", "/Create"], ["schtasks", "/Query"]):
                    return types.SimpleNamespace(
                        returncode=1, stdout="", stderr="ERROR: Access is denied."
                    )
                return types.SimpleNamespace(returncode=0, stdout="", stderr="")

            args = types.SimpleNamespace(port=None, no_grant=False)
            with mock.patch.dict(
                os.environ, {"APPDATA": str(appdata)}, clear=False
            ), mock.patch.object(
                fa.platform, "system", return_value="Windows"
            ), mock.patch.object(
                fa, "_run_service_cmd", side_effect=fake_run
            ), mock.patch.object(
                fa.subprocess, "Popen"
            ) as popen_mock:
                st = fa.service_install(args)
                self.assertEqual(st["backend"], "windows-startup-folder")
                self.assertTrue(fa.windows_startup_path().exists())
                popen_mock.assert_called_once()
                self.assertEqual(popen_mock.call_args[0][0][0], "wscript.exe")

                fa.service_uninstall(args)
                self.assertFalse(fa.windows_startup_path().exists())


class TestGuidedSetup(unittest.TestCase):
    def _make_flipper_cls(self, info_dict):
        class FakeFlipper:
            def __init__(self, _port=None):
                pass

            def __enter__(self):
                return self

            def __exit__(self, *exc):
                return False

            def info(self):
                return dict(info_dict)

        return FakeFlipper

    def test_setup_skips_enroll_when_key_active_and_installs_service(self):
        uid = "0123456789abcdef"
        fp = "0011223344556677"
        with tempfile.TemporaryDirectory() as tmp:
            fake_flipper = self._make_flipper_cls(
                {
                    "uid": uid,
                    "locked": "0",
                    "pin": "1",
                    "keys": "1",
                    "status": "ok",
                    "fps": [fp],
                }
            )
            args = types.SimpleNamespace(
                port=None, label="Test", require_uv=False, no_grant=False
            )
            with mock.patch.object(
                fa, "store_dir", return_value=Path(tmp)
            ), mock.patch.object(
                fa.os, "geteuid", return_value=1000, create=True
            ), mock.patch.object(
                fa, "Flipper", fake_flipper
            ), mock.patch.object(
                fa, "cmd_selftest"
            ) as selftest_mock, mock.patch.object(
                fa, "cmd_enroll"
            ) as enroll_mock, mock.patch.object(
                fa, "service_install", return_value={"state": "active"}
            ) as install_mock:
                fa.store_save(uid, {"uid": uid, "fingerprint": fp})
                fa.cmd_setup(args)
                self.assertTrue(fa.store_path(uid).exists())

            selftest_mock.assert_called_once()
            enroll_mock.assert_not_called()
            install_mock.assert_called_once()

    def test_setup_reenrolls_when_local_key_is_stale(self):
        uid = "0123456789abcdef"
        stale_fp = "0011223344556677"
        with tempfile.TemporaryDirectory() as tmp:
            fake_flipper = self._make_flipper_cls(
                {
                    "uid": uid,
                    "locked": "0",
                    "pin": "1",
                    "keys": "0",
                    "status": "none",
                    "fps": [],
                }
            )
            args = types.SimpleNamespace(
                port=None, label="Test", require_uv=False, no_grant=False
            )
            existed_at_enroll = []

            def fake_enroll(_args, flipper=None):
                existed_at_enroll.append(fa.store_path(uid).exists())

            with mock.patch.object(
                fa, "store_dir", return_value=Path(tmp)
            ), mock.patch.object(
                fa.os, "geteuid", return_value=1000, create=True
            ), mock.patch.object(
                fa, "Flipper", fake_flipper
            ), mock.patch.object(
                fa, "cmd_selftest"
            ) as selftest_mock, mock.patch.object(
                fa, "cmd_enroll", side_effect=fake_enroll
            ) as enroll_mock, mock.patch.object(
                fa, "service_install", return_value={"state": "active"}
            ) as install_mock:
                fa.store_save(uid, {"uid": uid, "fingerprint": stale_fp})
                fa.cmd_setup(args)

            selftest_mock.assert_called_once()
            enroll_mock.assert_called_once()
            self.assertEqual(existed_at_enroll, [False])
            install_mock.assert_called_once()

    def test_setup_refuses_locked_flipper_when_local_key_exists(self):
        uid = "0123456789abcdef"
        fp = "0011223344556677"
        with tempfile.TemporaryDirectory() as tmp:
            fake_flipper = self._make_flipper_cls(
                {
                    "uid": uid,
                    "locked": "1",
                    "pin": "1",
                    "keys": "1",
                    "status": "ok",
                    "fps": [],
                }
            )
            args = types.SimpleNamespace(
                port=None, label="Test", require_uv=False, no_grant=False
            )
            with mock.patch.object(
                fa, "store_dir", return_value=Path(tmp)
            ), mock.patch.object(
                fa.os, "geteuid", return_value=1000, create=True
            ), mock.patch.object(
                fa, "Flipper", fake_flipper
            ), mock.patch.object(
                fa, "cmd_selftest"
            ), mock.patch.object(
                fa, "cmd_enroll"
            ) as enroll_mock, mock.patch.object(
                fa, "service_install"
            ) as install_mock:
                fa.store_save(uid, {"uid": uid, "fingerprint": fp})
                with self.assertRaises(fa.Fail) as ctx:
                    fa.cmd_setup(args)
                self.assertIn("PIN", str(ctx.exception))
                self.assertTrue(fa.store_path(uid).exists())

            enroll_mock.assert_not_called()
            install_mock.assert_not_called()

    def test_setup_keeps_local_key_on_flipper_storage_error(self):
        uid = "0123456789abcdef"
        fp = "0011223344556677"
        with tempfile.TemporaryDirectory() as tmp:
            fake_flipper = self._make_flipper_cls(
                {
                    "uid": uid,
                    "locked": "0",
                    "pin": "1",
                    "keys": "0",
                    "status": "error",
                    "fps": [],
                }
            )
            args = types.SimpleNamespace(
                port=None, label="Test", require_uv=False, no_grant=False
            )
            with mock.patch.object(
                fa, "store_dir", return_value=Path(tmp)
            ), mock.patch.object(
                fa.os, "geteuid", return_value=1000, create=True
            ), mock.patch.object(
                fa, "Flipper", fake_flipper
            ), mock.patch.object(
                fa, "cmd_selftest"
            ), mock.patch.object(
                fa, "cmd_enroll"
            ) as enroll_mock, mock.patch.object(
                fa, "service_install"
            ) as install_mock:
                fa.store_save(uid, {"uid": uid, "fingerprint": fp})
                with self.assertRaises(fa.Fail) as ctx:
                    fa.cmd_setup(args)
                self.assertIn("error", str(ctx.exception).lower())
                self.assertTrue(fa.store_path(uid).exists())

            enroll_mock.assert_not_called()
            install_mock.assert_not_called()

    def test_setup_enrolls_when_key_missing_and_installs_service(self):
        uid = "0123456789abcdef"
        with tempfile.TemporaryDirectory() as tmp:
            fake_flipper = self._make_flipper_cls(
                {
                    "uid": uid,
                    "locked": "0",
                    "pin": "1",
                    "keys": "0",
                    "status": "none",
                    "fps": [],
                }
            )
            args = types.SimpleNamespace(
                port=None, label="Test", require_uv=False, no_grant=False
            )
            with mock.patch.object(
                fa, "store_dir", return_value=Path(tmp)
            ), mock.patch.object(
                fa.os, "geteuid", return_value=1000, create=True
            ), mock.patch.object(
                fa, "Flipper", fake_flipper
            ), mock.patch.object(
                fa, "cmd_selftest"
            ) as selftest_mock, mock.patch.object(
                fa, "cmd_enroll"
            ) as enroll_mock, mock.patch.object(
                fa, "service_install", return_value={"state": "active"}
            ) as install_mock:
                fa.cmd_setup(args)

            selftest_mock.assert_called_once()
            enroll_mock.assert_called_once()
            install_mock.assert_called_once()


class TestForgetIdempotency(unittest.TestCase):
    def _run_forget(self, replies):
        uid = "0123456789abcdef"
        fp = "0011223344556677"
        with tempfile.TemporaryDirectory() as tmp:

            class FakeFlipper:
                def __init__(self, _port=None):
                    pass

                def __enter__(self):
                    return self

                def __exit__(self, *exc):
                    return False

                def info(self):
                    return {
                        "uid": uid,
                        "locked": "0",
                        "pin": "1",
                        "keys": "0",
                        "status": "none",
                        "fps": [],
                    }

                def command(self, _line):
                    return replies

            args = types.SimpleNamespace(port=None, local_only=False, uid=None)
            with mock.patch.object(
                fa, "store_dir", return_value=Path(tmp)
            ), mock.patch.object(fa, "Flipper", FakeFlipper):
                fa.store_save(uid, {"uid": uid, "fingerprint": fp})
                fa.cmd_forget(args)
                return fa.store_path(uid).exists()

    def test_forget_deletes_local_record_on_ok_not_found_and_no_keys(self):
        for replies in (
            [("ok", ["revoked"], {"n": "1", "left": "0"})],
            [("error", ["not-found"], {})],
            [("error", ["no-keys"], {})],
        ):
            self.assertFalse(self._run_forget(replies))

    def test_forget_keeps_local_record_on_storage_error(self):
        uid = "0123456789abcdef"
        fp = "0011223344556677"
        with tempfile.TemporaryDirectory() as tmp:

            class FakeFlipper:
                def __init__(self, _port=None):
                    pass

                def __enter__(self):
                    return self

                def __exit__(self, *exc):
                    return False

                def info(self):
                    return {
                        "uid": uid,
                        "locked": "0",
                        "pin": "1",
                        "keys": "1",
                        "status": "ok",
                        "fps": [fp],
                    }

                def command(self, _line):
                    return [("error", ["storage"], {})]

            args = types.SimpleNamespace(port=None, local_only=False, uid=None)
            with mock.patch.object(
                fa, "store_dir", return_value=Path(tmp)
            ), mock.patch.object(fa, "Flipper", FakeFlipper):
                fa.store_save(uid, {"uid": uid, "fingerprint": fp})
                with self.assertRaises(fa.Fail):
                    fa.cmd_forget(args)
                self.assertTrue(fa.store_path(uid).exists())


class TestErrorText(unittest.TestCase):
    FIRMWARE_TOKENS = [
        "no-keys",
        "enclave",
        "integrity",
        "rollback",
        "not-found",
        "storage",
        "backoff",
        "counter-exhausted",
        "usage",
        "no-challenge",
        "expired",
        "rp-mismatch",
        "no-presence",
        "no-verification",
        "synced-credential",
        "bad-flags",
        "counter",
        "bad-signature",
        "invalid-key",
        "duplicate",
        "full",
        "cancelled",
        "locked",
    ]

    def test_all_firmware_error_tokens_return_plain_hints(self):
        for token in self.FIRMWARE_TOKENS:
            text = fa.error_text([("error", [token], {})])
            self.assertTrue(
                text.startswith(f"{token} ("),
                f"Expected plain hint for token '{token}', got: {text!r}",
            )
            self.assertTrue(text.endswith(")"))
            self.assertGreater(len(text), len(token) + 10)

        backoff = fa.error_text([("error", ["backoff"], {"s": "30"})])
        self.assertTrue(backoff.startswith("backoff s=30 ("))
        self.assertIn("PIN", backoff)

        full = fa.error_text([("error", ["full"], {"max": "4"})])
        self.assertTrue(full.startswith("full max=4 ("))
        self.assertIn("revoke", full)

    def test_unknown_error_and_empty_replies(self):
        self.assertEqual(fa.error_text([]), "no answer")
        self.assertEqual(fa.error_text([("ok", ["enrolled"], {})]), "no answer")
        self.assertEqual(
            fa.error_text([("error", ["future-token"], {"x": "1"})]),
            "future-token x=1",
        )


class TestEnrollNoPinWarning(unittest.TestCase):
    def _run_enroll(self, pin_value: str) -> str:
        import io
        from contextlib import redirect_stdout

        uid = "0123456789abcdef"
        pub = b"\x04" + bytes(range(64))
        fp = fa.fingerprint(pub)

        class FakeFlipper:
            def info(self):
                return {
                    "uid": uid,
                    "locked": "0",
                    "pin": pin_value,
                    "keys": "0",
                    "status": "none",
                    "fps": [],
                }

            def command(self, _line, timeout=None):
                return [("ok", ["enrolled"], {"fp": fp})]

            def close(self):
                pass

        class FakeClient:
            def make_credential(self, _options):
                cred = types.SimpleNamespace(
                    public_key="fake-cose-key",
                    credential_id=b"\x01\x02\x03\x04",
                )
                auth_data = types.SimpleNamespace(
                    flags=fa.FLAG_UP | fa.FLAG_UV,
                    credential_data=cred,
                )
                return types.SimpleNamespace(
                    response=types.SimpleNamespace(
                        attestation_object=types.SimpleNamespace(auth_data=auth_data)
                    )
                )

        fake_webauthn = types.SimpleNamespace(
            AuthenticatorSelectionCriteria=lambda **kw: kw,
            PublicKeyCredentialCreationOptions=lambda **kw: kw,
            PublicKeyCredentialParameters=lambda **kw: kw,
            PublicKeyCredentialRpEntity=lambda **kw: kw,
            PublicKeyCredentialType=types.SimpleNamespace(PUBLIC_KEY="public-key"),
            PublicKeyCredentialUserEntity=lambda **kw: kw,
            ResidentKeyRequirement=types.SimpleNamespace(DISCOURAGED="discouraged"),
            UserVerificationRequirement=types.SimpleNamespace(PREFERRED="preferred"),
        )

        args = types.SimpleNamespace(port=None, label="TestHost", require_uv=False)
        buf = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            with mock.patch.object(
                fa, "store_dir", return_value=Path(tmp)
            ), mock.patch.object(
                fa, "make_client", return_value=(FakeClient(), "fido2")
            ), mock.patch.object(
                fa, "cose_to_uncompressed", return_value=pub
            ), mock.patch.dict(
                "sys.modules",
                {
                    "fido2": types.SimpleNamespace(),
                    "fido2.webauthn": fake_webauthn,
                },
            ), redirect_stdout(
                buf
            ):
                fa.cmd_enroll(args, flipper=FakeFlipper())
        return buf.getvalue()

    def test_enroll_prints_no_pin_notice_when_pin_unset(self):
        out = self._run_enroll("0")
        self.assertIn(
            "Note: this Flipper has no PIN set, so there is nothing to unlock yet.",
            out,
        )

    def test_enroll_omits_no_pin_notice_when_pin_set(self):
        out = self._run_enroll("1")
        self.assertNotIn("no PIN set", out)


class TestRevokeClearsActiveGrant(unittest.TestCase):
    def test_forget_local_only_revokes_active_grant(self):
        uid = "0123456789abcdef"
        with tempfile.TemporaryDirectory() as tmp:
            args = types.SimpleNamespace(port=None, local_only=True, uid=uid)
            with mock.patch.object(
                fa, "store_dir", return_value=Path(tmp)
            ), mock.patch.object(
                fa.GrantClient, "revoke", return_value=True
            ) as revoke_mock:
                fa.store_save(uid, {"uid": uid, "fingerprint": "0011223344556677"})
                fa.cmd_forget(args)
                revoke_mock.assert_called_once()
                self.assertFalse(fa.store_path(uid).exists())

    def test_forget_device_backed_revokes_active_grant(self):
        uid = "0123456789abcdef"
        fp = "0011223344556677"

        class FakeFlipper:
            def __init__(self, _port=None):
                pass

            def __enter__(self):
                return self

            def __exit__(self, *exc):
                return False

            def info(self):
                return {
                    "uid": uid,
                    "locked": "0",
                    "pin": "1",
                    "keys": "1",
                    "status": "ok",
                    "fps": [fp],
                }

            def command(self, _line):
                return [("ok", ["revoked"], {"n": "1", "left": "0"})]

        with tempfile.TemporaryDirectory() as tmp:
            args = types.SimpleNamespace(port=None, local_only=False, uid=None)
            with mock.patch.object(
                fa, "store_dir", return_value=Path(tmp)
            ), mock.patch.object(fa, "Flipper", FakeFlipper), mock.patch.object(
                fa.GrantClient, "revoke", return_value=True
            ) as revoke_mock:
                fa.store_save(uid, {"uid": uid, "fingerprint": fp})
                fa.cmd_forget(args)
                revoke_mock.assert_called_once()
                self.assertFalse(fa.store_path(uid).exists())

    def test_revoke_all_revokes_active_grant(self):
        uid = "0123456789abcdef"
        fp = "0011223344556677"

        class FakeFlipper:
            def __init__(self, _port=None):
                pass

            def info(self):
                return {
                    "uid": uid,
                    "locked": "0",
                    "pin": "1",
                    "keys": "1",
                    "status": "ok",
                    "fps": [fp],
                }

            def command(self, _line):
                return [("ok", ["revoked", "all"], {})]

        with tempfile.TemporaryDirectory() as tmp:
            args = types.SimpleNamespace(port=None)
            with mock.patch.object(
                fa, "store_dir", return_value=Path(tmp)
            ), mock.patch.object(fa, "Flipper", FakeFlipper), mock.patch.object(
                fa.GrantClient, "revoke", return_value=True
            ) as revoke_mock:
                fa.store_save(uid, {"uid": uid, "fingerprint": fp})
                fa.cmd_revoke_all(args)
                revoke_mock.assert_called_once()
                self.assertFalse(fa.store_path(uid).exists())

    def test_revoke_all_does_not_revoke_grant_on_error(self):
        uid = "0123456789abcdef"
        fp = "0011223344556677"

        class FakeFlipper:
            def __init__(self, _port=None):
                pass

            def info(self):
                return {
                    "uid": uid,
                    "locked": "0",
                    "pin": "1",
                    "keys": "1",
                    "status": "ok",
                    "fps": [fp],
                }

            def command(self, _line):
                return [("error", ["storage"], {})]

        with tempfile.TemporaryDirectory() as tmp:
            args = types.SimpleNamespace(port=None)
            with mock.patch.object(
                fa, "store_dir", return_value=Path(tmp)
            ), mock.patch.object(fa, "Flipper", FakeFlipper), mock.patch.object(
                fa.GrantClient, "revoke", return_value=True
            ) as revoke_mock:
                fa.store_save(uid, {"uid": uid, "fingerprint": fp})
                with self.assertRaises(fa.Fail) as ctx:
                    fa.cmd_revoke_all(args)
                self.assertIn("SD card", str(ctx.exception))
                revoke_mock.assert_not_called()
                self.assertTrue(fa.store_path(uid).exists())


if __name__ == "__main__":
    unittest.main()
