#!/usr/bin/env python3
"""flipware-auth for Windows and Linux: unlock a PIN-locked Flipper over USB with a
device-bound FIDO2 credential (Windows Hello, or a FIDO2 security key on Windows
and Linux). Protocol and threat model: documentation/HostAuth.md.

Status: run against a real Flipper in December 2026 (documentation/HostAuthHardwareTest.md
section B). Written against python-fido2 2.x and the Flipper's v2 protocol; `selftest`
checks the parts that need no authenticator.

Needs: pip install "fido2>=2.0" pyserial
"""

import argparse
import base64
import datetime
import hashlib
import json
import math
import os
import platform
import re
import select
import shutil
import signal
import socket
import struct
import subprocess
import sys
import time
from pathlib import Path

RP_ID = "hostauth.flipware.local"
ORIGIN = "https://hostauth.flipware.local"
TAG = b"flipware-hostauth-v2"
BINDING_LEN = len(TAG) + 2 + 8 + 4 + 4 + 32
PROTOCOL = "2"
FLAG_UP, FLAG_UV, FLAG_BE, FLAG_BS = 0x01, 0x04, 0x08, 0x10
FLIPPER_VID, FLIPPER_PID = 0x0483, 0x5740
WATCH_POLL_SECONDS = 2.0
GRANT_MAX_HOURS = 2.0
GRANT_DEFAULT_HOURS = 1.0
GRANT_DEFAULT_MAX_UNLOCKS = 25
UDEV_RULES_FILENAME = "70-flipware-hostauth.rules"
UDEV_RULES_PATH = Path("/etc/udev/rules.d") / UDEV_RULES_FILENAME
SYSTEMD_SERVICE_NAME = "flipware-auth.service"
WINDOWS_TASK_NAME = "FlipwareHostAuth"
WINDOWS_STARTUP_SCRIPT_NAME = "FlipwareHostAuth.vbs"


class Fail(Exception):
    pass


class ApprovalLost(Exception):
    """Raised when the authenticator requires fresh user presence or verification."""

    pass


# ======================
# Pieces that need no I/O
# ======================


def b64url(data: bytes) -> str:
    return base64.urlsafe_b64encode(data).rstrip(b"=").decode()


def b64url_decode(text: str) -> bytes:
    if "=" in text:
        raise ValueError("padded")
    return base64.urlsafe_b64decode(text + "=" * (-len(text) % 4))


def client_data_json(challenge_b64: str) -> bytes:
    """Byte for byte what the Flipper rebuilds (and what CollectedClientData.create makes)."""
    return json.dumps(
        {
            "type": "webauthn.get",
            "challenge": challenge_b64,
            "origin": ORIGIN,
            "crossOrigin": False,
        },
        separators=(",", ":"),
    ).encode()


def parse_binding(raw: bytes):
    """tag || action || uid_len || uid || epoch(BE) || counter(BE) || nonce"""
    if len(raw) != BINDING_LEN or not raw.startswith(TAG):
        return None
    i = len(TAG)
    action, uid_len = raw[i], raw[i + 1]
    if uid_len != 8:
        return None
    uid = raw[i + 2 : i + 10]
    epoch, counter = struct.unpack(">II", raw[i + 10 : i + 18])
    return {"action": action, "uid": uid.hex(), "epoch": epoch, "counter": counter}


def validate_uid(uid: str) -> str:
    if not isinstance(uid, str) or not re.fullmatch(r"[0-9a-f]{16}", uid):
        raise Fail(
            f"Invalid Flipper UID {uid!r}: expected 16 lowercase hex characters."
        )
    return uid


def fingerprint(pub65: bytes) -> str:
    return hashlib.sha256(pub65).digest()[:8].hex()


def grouped(fp: str) -> str:
    return "-".join(fp[i : i + 4] for i in range(0, len(fp), 4))


def sanitize_label(label: str) -> str:
    text = "".join(c if 0x20 <= ord(c) <= 0x7E else "?" for c in label).strip()
    return text[:29].strip() or "computer"


def cose_to_uncompressed(cose) -> bytes:
    # COSE_Key EC2: 1 (kty) = 2, 3 (alg) = -7 (ES256), -1 (crv) = 1 (P-256), -2 x, -3 y
    if cose.get(1) != 2 or cose.get(3) != -7 or cose.get(-1) != 1:
        raise Fail(
            "The authenticator did not make a P-256 (ES256) key; the Flipper only verifies P-256."
        )
    x, y = cose[-2], cose[-3]
    if len(x) != 32 or len(y) != 32:
        raise Fail("Unexpected key size from the authenticator.")
    return b"\x04" + x + y


def check_device_bound(flags: int):
    if flags & (FLAG_BE | FLAG_BS):
        raise Fail(
            "This credential is backup-eligible (a synced passkey). The Flipper only accepts "
            "device-bound credentials, so it would refuse every sign-in. Use a security key, "
            "or a Windows Hello credential that is not synced."
        )


# ======
# Serial
# ======


def flipper_ports() -> list[str]:
    from serial.tools import list_ports

    return [
        p.device
        for p in list_ports.comports()
        if p.vid == FLIPPER_VID and p.pid == FLIPPER_PID
    ]


class Flipper:
    def __init__(self, port=None):
        import serial

        if port is None:
            found = flipper_ports()
            if not found:
                raise Fail("No Flipper found on USB.")
            if len(found) > 1:
                raise Fail(
                    "Several Flippers found, pick one with --port: " + ", ".join(found)
                )
            port = found[0]
        self.ser = serial.Serial(port, 115200, timeout=0.05)
        self.ser.dtr = True  # the Flipper starts its shell on DTR
        self.buf = ""
        try:
            self.sync()
        except Exception:
            self.close()
            raise

    def close(self):
        try:
            if getattr(self, "ser", None) is not None and self.ser.is_open:
                self.ser.close()
        except Exception:
            pass

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc, tb):
        self.close()
        return False

    def _read_until_prompt(self, timeout):
        deadline = time.monotonic() + timeout
        while True:
            idx = self.buf.find(">: ")
            if idx >= 0:
                text, self.buf = self.buf[:idx], self.buf[idx + 3 :]
                lines = []
                for line in text.replace("\r", "\n").split("\n"):
                    clean = "".join(ch for ch in line if ch.isprintable())
                    # drop ANSI colour codes
                    while "[" in clean and "m" in clean[clean.find("[") :]:
                        start = clean.find("[")
                        end = clean.find("m", start)
                        if end < 0 or not all(
                            c in "0123456789;" for c in clean[start + 1 : end]
                        ):
                            break
                        clean = clean[:start] + clean[end + 1 :]
                    clean = clean.strip()
                    if clean:
                        lines.append(clean)
                return lines
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                break
            waiting = self.ser.in_waiting
            if waiting > 0:
                chunk = self.ser.read(waiting)
            else:
                read_timeout = min(remaining, 0.5)
                if self.ser.timeout != read_timeout:
                    self.ser.timeout = read_timeout
                chunk = self.ser.read(1)
            if chunk:
                self.buf += chunk.decode("utf-8", "replace")
        raise Fail("Timed out waiting for the Flipper prompt.")

    def sync(self):
        self.ser.write(b"\r")
        self._read_until_prompt(5)

    def command(self, line, timeout=5.0):
        self.ser.write(line.encode() + b"\r")
        # Stale prompts (the banner's, or one from sync()'s empty line) can still be
        # queued. Skip ahead to the shell's echo of this command and use what follows.
        deadline = time.monotonic() + timeout
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise Fail("Timed out waiting for the Flipper's reply.")
            block = self._read_until_prompt(remaining)
            echoes = [i for i, l in enumerate(block) if l.endswith(line)]
            if echoes:
                lines = block[echoes[-1] + 1 :]
                break
        if any("cannot be run while an application is open" in l for l in lines):
            raise Fail(
                "An app is open on the Flipper. Go back to the desktop, then try again."
            )
        replies = []
        for l in lines:
            if not l.startswith("hostauth-"):
                continue
            parts = l.split(" ")
            kind = parts[0][len("hostauth-") :]
            fields, words = {}, []
            for p in parts[1:]:
                if "=" in p:
                    k, v = p.split("=", 1)
                    fields[k] = v
                else:
                    words.append(p)
            if " label=" in l:
                fields["label"] = l.split(" label=", 1)[1]
            replies.append((kind, words, fields))
        return replies

    def info(self):
        replies = self.command("hostauth info")
        info = next((f for k, w, f in replies if k == "info"), None)
        if not info or "uid" not in info:
            raise Fail(
                "This Flipper doesn't answer `hostauth info`. Is it running Flipware with host sign-in?"
            )
        if info.get("v") != PROTOCOL or info.get("rp") != RP_ID:
            raise Fail(
                f"This Flipper speaks host sign-in v{info.get('v')}; this tool speaks v{PROTOCOL}."
            )
        info["uid"] = validate_uid(info["uid"])
        info["fps"] = [f.get("fp") for k, w, f in replies if k == "key"]
        return info


ERROR_HINTS = {
    "no-keys": "no computers are enrolled on this Flipper; unlock with the PIN and enroll",
    "enclave": "the Flipper's security chip is busy; wait a moment and try again",
    "integrity": "the Flipper's key list failed verification; unlock with the PIN, run revoke-all, and enroll again",
    "rollback": "the Flipper's key list is outdated; unlock with the PIN, run revoke-all, and enroll again",
    "not-found": "this key is not enrolled on the Flipper; check status or enroll again",
    "storage": "could not read or write the Flipper's key storage; check the SD card and try again",
    "backoff": "too many failed sign-ins; wait for the timer to expire, or unlock with the PIN",
    "counter-exhausted": "the Flipper's sign-in counter is exhausted; unlock with the PIN, run revoke-all, and enroll again",
    "usage": "the Flipper rejected the command format; update the CLI or retry",
    "no-challenge": "no active sign-in challenge on the Flipper; retry unlock",
    "expired": "the sign-in challenge expired; retry unlock and approve more quickly",
    "rp-mismatch": "authenticator relying party did not match; re-enroll this computer",
    "no-presence": "user presence was not confirmed; touch or approve the authenticator and try again",
    "no-verification": "user verification is required; approve with biometrics or PIN and try again",
    "synced-credential": "synced passkeys are not accepted; use a device-bound key",
    "bad-flags": "authenticator returned unsupported flags; use a compatible device-bound authenticator",
    "counter": "authenticator sign counter did not advance; unlock with the PIN, revoke this key, and enroll again",
    "bad-signature": "signature did not match any enrolled key; unlock with the PIN, forget, and enroll again",
    "invalid-key": "the Flipper rejected the public key format; use a supported P-256 authenticator",
    "duplicate": "this key is already enrolled on the Flipper",
    "full": "the Flipper's enrolled computer slots are full; revoke an old computer and try again",
    "cancelled": "enrollment was cancelled on the Flipper; run enroll again and hold OK to confirm",
    "locked": "unlock the Flipper with its PIN first",
}


def error_text(replies):
    for kind, words, fields in replies:
        if kind == "error":
            code = words[0] if words else "unknown"
            base = " ".join((words or [code]) + [f"{k}={v}" for k, v in fields.items()])
            hint = ERROR_HINTS.get(code, "")
            return f"{base} ({hint})" if hint else base
    return "no answer"


# ==========
# Local keys
# ==========


def store_dir() -> Path:
    if platform.system() == "Windows":
        base = Path(os.environ.get("APPDATA", Path.home()))
    else:
        base = Path(os.environ.get("XDG_CONFIG_HOME", Path.home() / ".config"))
    return base / "Flipware" / "hostauth-fido2"


def store_path(uid: str) -> Path:
    uid = validate_uid(uid)
    base = store_dir()
    path = base / f"{uid}.json"
    if path.resolve().parent != base.resolve():
        raise Fail(f"Refusing to access key path outside {base}.")
    return path


def store_save(uid, record):
    path = store_path(uid)
    d = store_dir()
    d.mkdir(parents=True, exist_ok=True)
    try:
        os.chmod(d, 0o700)
    except OSError:
        pass
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(record, indent=2))
    os.replace(tmp, path)


def store_load(uid):
    try:
        return json.loads(store_path(uid).read_text())
    except FileNotFoundError:
        raise Fail(f"No key for Flipper {uid} on this computer. Run `enroll` first.")


def stored_uids() -> list[str]:
    d = store_dir()
    if not d.exists():
        return []
    return sorted(p.stem for p in d.glob("*.json"))


def resolve_grant_uid(requested: str | None) -> str:
    if requested:
        return requested.lower()
    uids = stored_uids()
    if not uids:
        raise Fail(
            "This computer has no Flipper key. Run `flipware-auth enroll` first."
        )
    if len(uids) > 1:
        raise Fail(
            f"This computer has keys for several Flippers ({', '.join(uids)}). Pick one with --uid."
        )
    return uids[0]


def validate_grant_hours(hours: float) -> float:
    if not math.isfinite(hours) or hours <= 0 or hours > GRANT_MAX_HOURS:
        raise Fail(
            f"--hours {hours} is out of range: use more than 0 and at most {GRANT_MAX_HOURS:g} "
            "(a grant is deliberately short)."
        )
    return float(hours)


def validate_max_unlocks(value: int) -> int:
    if value <= 0:
        raise Fail("--max-unlocks needs a positive number.")
    return int(value)


def format_duration(seconds: int) -> str:
    h = seconds // 3600
    m = (seconds % 3600) // 60
    if h > 0:
        return f"{h} h {m} min"
    return f"{max(m, 1 if seconds > 0 else 0)} min"


# =============
# Authenticator
# =============


def linux_udev_remediation_message(rules_source: str | None = None) -> str:
    src = rules_source or UDEV_RULES_FILENAME
    return (
        "No FIDO2 security key found or accessible over USB HID.\n"
        "Make sure your security key is plugged in. On Linux, USB HID access requires udev rules:\n"
        f"  sudo cp {src} /etc/udev/rules.d/\n"
        "  sudo udevadm control --reload-rules && sudo udevadm trigger\n"
        "Then unplug and replug your security key and try again."
    )


def _is_tty() -> bool:
    try:
        return bool(sys.stdin is not None and sys.stdin.isatty())
    except Exception:
        return False


def _has_graphical_session() -> bool:
    return bool(os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY"))


def _notify_desktop(title: str, body: str) -> bool:
    notify = shutil.which("notify-send")
    if not notify:
        return False
    try:
        res = subprocess.run(
            [notify, "-a", "flipware-auth", title, body],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            timeout=5,
            check=False,
        )
        return res.returncode == 0
    except Exception:
        return False


def _unescape_assuan(value: str) -> str:
    return re.sub(r"%([0-9A-Fa-f]{2})", lambda m: chr(int(m.group(1), 16)), value)


def _request_pin_pinentry(pinentry_bin: str) -> str:
    script = (
        "SETTITLE Flipware Host Sign-In\n"
        "SETDESC Enter the PIN for your FIDO2 security key to unlock Flipper Zero.\n"
        "SETPROMPT PIN:\n"
        "GETPIN\n"
        "BYE\n"
    )
    try:
        res = subprocess.run(
            [pinentry_bin],
            input=script,
            text=True,
            capture_output=True,
            timeout=60,
            check=False,
        )
    except subprocess.TimeoutExpired:
        raise Fail("Timed out waiting for FIDO2 security key PIN entry.")
    except OSError as e:
        raise Fail(f"Failed to launch {pinentry_bin}: {e}")

    pin = None
    saw_ok_after_getpin = False
    for line in (res.stdout or "").splitlines():
        if line.startswith("D "):
            pin = _unescape_assuan(line[2:])
        elif line.startswith("ERR "):
            lower = line.lower()
            if "83886179" in line or "cancel" in lower:
                raise Fail("Security key PIN entry was cancelled.")
            raise Fail(
                "Graphical pinentry failed to read the FIDO2 security key PIN. "
                "Ensure your desktop session is unlocked, or run `flipware-auth unlock` in a terminal."
            )
        elif line == "OK" and pin is not None:
            saw_ok_after_getpin = True

    if pin is not None and (saw_ok_after_getpin or res.returncode == 0):
        return pin
    raise Fail("Security key PIN entry did not return a PIN.")


def _request_pin_askpass(cmd: list[str]) -> str:
    try:
        res = subprocess.run(
            cmd,
            stdin=subprocess.DEVNULL,
            text=True,
            capture_output=True,
            timeout=60,
            check=False,
        )
    except subprocess.TimeoutExpired:
        raise Fail("Timed out waiting for FIDO2 security key PIN entry.")
    except OSError as e:
        raise Fail(f"Failed to launch graphical PIN helper: {e}")

    if res.returncode != 0:
        raise Fail("Security key PIN entry was cancelled.")
    return (res.stdout or "").rstrip("\r\n")


def _request_pin_gui() -> str:
    if not _has_graphical_session():
        raise Fail(
            "Cannot prompt for FIDO2 security key PIN without a terminal or graphical session "
            "(DISPLAY/WAYLAND_DISPLAY is unset). Unlock from a desktop session with pinentry installed, "
            "or run `flipware-auth unlock` in a terminal."
        )

    for candidate in (
        "pinentry-gnome3",
        "pinentry-qt",
        "pinentry-gtk-2",
        "pinentry-qt5",
        "pinentry",
    ):
        found = shutil.which(candidate)
        if found:
            return _request_pin_pinentry(found)

    zenity = shutil.which("zenity")
    if zenity:
        return _request_pin_askpass(
            [zenity, "--password", "--title=Flipware Host Sign-In"]
        )

    kdialog = shutil.which("kdialog")
    if kdialog:
        return _request_pin_askpass(
            [
                kdialog,
                "--password",
                "Enter your FIDO2 security key PIN to unlock Flipper Zero:",
                "--title",
                "Flipware Host Sign-In",
            ]
        )

    askpass_env = os.environ.get("SSH_ASKPASS", "").strip()
    askpass = shutil.which(askpass_env) if askpass_env else None
    if not askpass:
        askpass = shutil.which("ssh-askpass")
    if askpass:
        return _request_pin_askpass(
            [askpass, "Security key PIN for Flipware Host Sign-In:"]
        )

    raise Fail(
        "Cannot prompt for FIDO2 security key PIN without a terminal: no graphical pinentry or "
        "askpass helper (pinentry, zenity, kdialog, ssh-askpass) was found. "
        "Install pinentry (or zenity/kdialog) for background PIN prompts, "
        "or run `flipware-auth unlock` in a terminal."
    )


def make_client(interactive: bool = True):
    """Windows: the system WebAuthn API (Windows Hello and security keys, with
    Windows' own prompts). Elsewhere: the first FIDO2 security key on USB."""
    from fido2.client import ClientDataCollector, UserInteraction
    from fido2.webauthn import CollectedClientData, PublicKeyCredentialCreationOptions

    class Collector(ClientDataCollector):
        # Our own client data: never derived from anything but the challenge bytes
        def collect_client_data(self, options):
            if isinstance(options, PublicKeyCredentialCreationOptions):
                cd = CollectedClientData.create(
                    type="webauthn.create", challenge=options.challenge, origin=ORIGIN
                )
            else:
                cd = CollectedClientData(client_data_json(b64url(options.challenge)))
            return cd, RP_ID

    if platform.system() == "Windows":
        from fido2.client.windows import WindowsClient

        if WindowsClient.is_available():
            return WindowsClient(client_data_collector=Collector()), "windows-webauthn"

    from fido2.client import Fido2Client
    from fido2.hid import CtapHidDevice

    class Prompt(UserInteraction):
        def prompt_up(self):
            print("Touch your security key...", flush=True)
            if not _is_tty() and platform.system() == "Linux":
                _notify_desktop(
                    "Flipware Host Sign-In",
                    "Touch your FIDO2 security key to unlock Flipper Zero.",
                )

        def request_pin(self, permissions, rp_id):
            if not _is_tty():
                return _request_pin_gui()
            import getpass

            return getpass.getpass("Security key PIN: ")

    class FailClosedInteraction(UserInteraction):
        def prompt_up(self):
            raise ApprovalLost(
                "hardware security key requires fresh physical touch (user presence)"
            )

        def request_pin(self, permissions, rp_id):
            raise ApprovalLost("authenticator requires fresh PIN/user verification")

    dev = next(CtapHidDevice.list_devices(), None)
    if dev is None:
        if platform.system() == "Linux":
            raise Fail(linux_udev_remediation_message())
        raise Fail("No FIDO2 security key found (and no Windows WebAuthn API).")
    interaction = Prompt() if interactive else FailClosedInteraction()
    return (
        Fido2Client(
            dev, client_data_collector=Collector(), user_interaction=interaction
        ),
        "ctap-hid",
    )


# ===========
# Timed grant
# ===========


def grant_socket_path() -> Path:
    return store_dir() / "grant.sock"


def grant_pipe_name() -> str:
    tag = hashlib.sha256(str(store_dir()).encode()).hexdigest()[:16]
    return rf"\\.\pipe\flipware-hostauth-grant-{tag}"


def grant_log_path() -> Path:
    return store_dir() / "grant.log"


def grant_log(text: str):
    d = store_dir()
    d.mkdir(parents=True, exist_ok=True)
    try:
        os.chmod(d, 0o700)
    except OSError:
        pass
    ts = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    path = grant_log_path()
    try:
        flags = os.O_WRONLY | os.O_CREAT | os.O_APPEND
        fd = os.open(path, flags, 0o600)
        try:
            os.write(fd, f"{ts} {text}\n".encode())
        finally:
            os.close(fd)
    except OSError:
        pass


def _read_socket_line(
    conn: socket.socket, limit: int = 1024, within: float = 3.0
) -> str | None:
    buf = bytearray()
    deadline = time.monotonic() + within
    while len(buf) < limit:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            return None
        conn.settimeout(min(remaining, 1.0))
        try:
            chunk = conn.recv(1)
        except OSError:
            return None
        if not chunk:
            return None
        if chunk == b"\n":
            return buf.decode("utf-8", "replace").rstrip("\r")
        buf.extend(chunk)
    return None


def _write_socket_line(conn: socket.socket, text: str):
    try:
        conn.sendall((text + "\n").encode("utf-8"))
    except OSError:
        pass


def _check_peer_uid(conn: socket.socket) -> bool:
    if hasattr(socket, "SO_PEERCRED"):
        try:
            creds = conn.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, 12)
            _pid, uid, _gid = struct.unpack("3i", creds)
            return uid == os.geteuid()
        except OSError:
            return False
    return True


def _is_valid_challenge_token(text: str) -> bool:
    if len(text) != 94:
        return False
    for ch in text:
        if not (ch.isascii() and (ch.isalnum() or ch in "-_")):
            return False
    return True


class GrantServer:
    """In-memory timed unlock grant handler. Never writes tokens or secrets to disk."""

    def __init__(self, record: dict, deadline: float, max_unlocks: int, signer):
        self.record = record
        self.deadline = deadline
        self.unlocks_left = max_unlocks
        self.signer = signer
        self.revoked = False

    def handle_line(self, line: str) -> str:
        parts = line.strip().split(" ")
        cmd = parts[0] if parts else ""
        if cmd == "status":
            left = int(max(0, self.deadline - time.monotonic()))
            return f"ok uid={self.record['uid']} seconds={left} unlocks-left={self.unlocks_left}"
        if cmd == "revoke":
            grant_log("revoked by client")
            self.revoked = True
            return "ok"
        if cmd == "sign" and len(parts) == 2:
            reply = self._sign(parts[1])
            grant_log(
                f"sign -> {'ok' if reply.startswith('ok ') else reply} ({self.unlocks_left} left)"
            )
            return reply
        return "error usage"

    def _sign(self, challenge_text: str) -> str:
        if time.monotonic() >= self.deadline:
            self.revoked = True
            return "error grant-expired"
        if self.unlocks_left <= 0:
            return "error unlock-limit-reached"
        if not _is_valid_challenge_token(challenge_text):
            return "error not-an-unlock-for-this-flipper"
        try:
            raw = b64url_decode(challenge_text)
        except ValueError:
            return "error not-an-unlock-for-this-flipper"
        binding = parse_binding(raw)
        if (
            not binding
            or binding["action"] != 1
            or binding["uid"] != self.record["uid"]
        ):
            return "error not-an-unlock-for-this-flipper"
        try:
            auth_data, signature = self.signer(raw, challenge_text)
            check_device_bound(auth_data[32])
            if len(auth_data) != 37 or not (auth_data[32] & FLAG_UP):
                raise ApprovalLost("authenticator did not confirm user presence")
            if self.record.get("uv") and not (auth_data[32] & FLAG_UV):
                raise ApprovalLost("authenticator did not confirm user verification")
            self.unlocks_left -= 1
            return f"ok {auth_data.hex()} {signature.hex()}"
        except ApprovalLost as e:
            self.revoked = True
            grant_log(f"approval lost: {e}")
            return "error approval-lost"
        except Exception as e:
            self.revoked = True
            grant_log(f"approval lost: {e}")
            return "error approval-lost"


def _run_unix_grant_server(server: GrantServer, sock_path: Path, stop_flag):
    d = sock_path.parent
    d.mkdir(parents=True, exist_ok=True)
    try:
        os.chmod(d, 0o700)
    except OSError:
        pass
    try:
        sock_path.unlink()
    except FileNotFoundError:
        pass

    listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    try:
        listener.bind(str(sock_path))
        os.chmod(sock_path, 0o600)
        listener.listen(4)
        listener.setblocking(False)
        while not server.revoked and not stop_flag[0]:
            remaining = server.deadline - time.monotonic()
            if remaining <= 0:
                break
            ready, _, _ = select.select([listener], [], [], min(remaining, 0.5))
            if not ready:
                continue
            try:
                conn, _ = listener.accept()
            except OSError:
                continue
            try:
                if not _check_peer_uid(conn):
                    _write_socket_line(conn, "error not-allowed")
                    continue
                line = _read_socket_line(conn)
                if line is None:
                    continue
                reply = server.handle_line(line)
                _write_socket_line(conn, reply)
            finally:
                conn.close()
    finally:
        listener.close()
        try:
            sock_path.unlink()
        except OSError:
            pass


def _win32_owner_security_attributes():
    import ctypes
    from ctypes import wintypes

    class SECURITY_ATTRIBUTES(ctypes.Structure):
        _fields_ = [
            ("nLength", wintypes.DWORD),
            ("lpSecurityDescriptor", wintypes.LPVOID),
            ("bInheritHandle", wintypes.BOOL),
        ]

    advapi32 = ctypes.windll.advapi32
    kernel32 = ctypes.windll.kernel32
    sd = wintypes.LPVOID()
    # Owner-only DACL (no other local accounts can connect to the grant pipe)
    ok = advapi32.ConvertStringSecurityDescriptorToSecurityDescriptorW(
        "D:P(A;;GA;;;OW)", 1, ctypes.byref(sd), None
    )
    if not ok:
        return None, None, kernel32
    sa = SECURITY_ATTRIBUTES()
    sa.nLength = ctypes.sizeof(SECURITY_ATTRIBUTES)
    sa.lpSecurityDescriptor = sd
    sa.bInheritHandle = False
    return sa, sd, kernel32


def _run_windows_grant_server(server: GrantServer, pipe_name: str, stop_flag):
    import ctypes
    from ctypes import wintypes

    PIPE_ACCESS_DUPLEX = 0x00000003
    FILE_FLAG_OVERLAPPED = 0x40000000
    PIPE_TYPE_BYTE = 0x00000000
    PIPE_READMODE_BYTE = 0x00000000
    PIPE_WAIT = 0x00000000
    PIPE_REJECT_REMOTE_CLIENTS = 0x00000008
    INVALID_HANDLE_VALUE = wintypes.HANDLE(-1).value
    ERROR_IO_PENDING = 997
    ERROR_PIPE_CONNECTED = 535
    WAIT_OBJECT_0 = 0x00000000

    class OVERLAPPED(ctypes.Structure):
        _fields_ = [
            ("Internal", ctypes.c_void_p),
            ("InternalHigh", ctypes.c_void_p),
            ("Offset", wintypes.DWORD),
            ("OffsetHigh", wintypes.DWORD),
            ("hEvent", wintypes.HANDLE),
        ]

    sa, sd, kernel32 = _win32_owner_security_attributes()
    sa_ptr = ctypes.byref(sa) if sa is not None else None
    event = kernel32.CreateEventW(None, True, False, None)
    try:
        while not server.revoked and not stop_flag[0]:
            remaining = server.deadline - time.monotonic()
            if remaining <= 0:
                break
            pipe = kernel32.CreateNamedPipeW(
                pipe_name,
                PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                PIPE_TYPE_BYTE
                | PIPE_READMODE_BYTE
                | PIPE_WAIT
                | PIPE_REJECT_REMOTE_CLIENTS,
                1,
                2048,
                2048,
                0,
                sa_ptr,
            )
            if pipe == INVALID_HANDLE_VALUE:
                time.sleep(0.2)
                continue
            try:
                kernel32.ResetEvent(event)
                ov = OVERLAPPED()
                ov.hEvent = event
                connected = kernel32.ConnectNamedPipe(pipe, ctypes.byref(ov))
                if not connected:
                    err = kernel32.GetLastError()
                    if err == ERROR_IO_PENDING:
                        while not server.revoked and not stop_flag[0]:
                            rem = server.deadline - time.monotonic()
                            if rem <= 0:
                                break
                            wait_ms = int(min(rem, 0.5) * 1000)
                            rc = kernel32.WaitForSingleObject(event, max(1, wait_ms))
                            if rc == WAIT_OBJECT_0:
                                connected = True
                                break
                    elif err == ERROR_PIPE_CONNECTED:
                        connected = True
                if not connected or server.revoked or stop_flag[0]:
                    kernel32.CancelIo(pipe)
                    continue
                buf = ctypes.create_string_buffer(1024)
                nread = wintypes.DWORD(0)
                if (
                    kernel32.ReadFile(pipe, buf, 1024, ctypes.byref(nread), None)
                    and nread.value > 0
                ):
                    line = (
                        buf.raw[: nread.value]
                        .decode("utf-8", "replace")
                        .splitlines()[0]
                    )
                    reply = (server.handle_line(line) + "\n").encode("utf-8")
                    nwritten = wintypes.DWORD(0)
                    kernel32.WriteFile(
                        pipe, reply, len(reply), ctypes.byref(nwritten), None
                    )
                    kernel32.FlushFileBuffers(pipe)
                kernel32.DisconnectNamedPipe(pipe)
            finally:
                kernel32.CloseHandle(pipe)
    finally:
        if event:
            kernel32.CloseHandle(event)
        if sd is not None:
            kernel32.LocalFree(sd)


class GrantClient:
    """IPC client for the background grant-serve process."""

    @staticmethod
    def _request_unix(line: str, sock_path: Path | None = None) -> str | None:
        path = sock_path or grant_socket_path()
        if not path.exists():
            return None
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        try:
            s.settimeout(5.0)
            s.connect(str(path))
            _write_socket_line(s, line)
            return _read_socket_line(s, within=5.0)
        except OSError:
            return None
        finally:
            s.close()

    @staticmethod
    def _request_windows(line: str, pipe_name: str | None = None) -> str | None:
        import ctypes
        from ctypes import wintypes

        GENERIC_READ = 0x80000000
        GENERIC_WRITE = 0x40000000
        OPEN_EXISTING = 3
        INVALID_HANDLE_VALUE = wintypes.HANDLE(-1).value
        kernel32 = ctypes.windll.kernel32
        target = pipe_name or grant_pipe_name()
        handle = kernel32.CreateFileW(
            target, GENERIC_READ | GENERIC_WRITE, 0, None, OPEN_EXISTING, 0, None
        )
        if handle == INVALID_HANDLE_VALUE:
            return None
        try:
            payload = (line + "\n").encode("utf-8")
            nwritten = wintypes.DWORD(0)
            if not kernel32.WriteFile(
                handle, payload, len(payload), ctypes.byref(nwritten), None
            ):
                return None
            buf = ctypes.create_string_buffer(2048)
            nread = wintypes.DWORD(0)
            if (
                not kernel32.ReadFile(handle, buf, 2048, ctypes.byref(nread), None)
                or nread.value == 0
            ):
                return None
            return buf.raw[: nread.value].decode("utf-8", "replace").splitlines()[0]
        finally:
            kernel32.CloseHandle(handle)

    @classmethod
    def request(cls, line: str, endpoint=None) -> str | None:
        if platform.system() == "Windows":
            return cls._request_windows(line, endpoint)
        return cls._request_unix(line, endpoint)

    @classmethod
    def status(cls, endpoint=None) -> dict | None:
        reply = cls.request("status", endpoint=endpoint)
        if not reply or not reply.startswith("ok "):
            return None
        fields = {}
        for part in reply.split(" ")[1:]:
            if "=" in part:
                k, v = part.split("=", 1)
                fields[k] = v
        try:
            return {
                "uid": fields["uid"],
                "seconds": int(fields["seconds"]),
                "unlocks_left": int(fields["unlocks-left"]),
            }
        except (KeyError, ValueError):
            return None

    @classmethod
    def sign(cls, challenge: str, endpoint=None):
        reply = cls.request(f"sign {challenge}", endpoint=endpoint)
        if reply is None:
            return ("no-grant", None)
        parts = reply.split(" ")
        if len(parts) == 3 and parts[0] == "ok":
            try:
                return ("signed", (bytes.fromhex(parts[1]), bytes.fromhex(parts[2])))
            except ValueError:
                pass
        return ("refused", reply)

    @classmethod
    def revoke(cls, endpoint=None) -> bool:
        reply = cls.request("revoke", endpoint=endpoint)
        if reply is None:
            if platform.system() != "Windows":
                try:
                    (endpoint or grant_socket_path()).unlink()
                except OSError:
                    pass
            return False
        return reply == "ok"


def _make_fido2_grant_signer(client, record: dict):
    """Build a fail-closed FIDO2 signer for grant-serve."""
    from fido2.webauthn import (
        PublicKeyCredentialDescriptor,
        PublicKeyCredentialRequestOptions,
        PublicKeyCredentialType,
        UserVerificationRequirement,
    )

    cred_id = b64url_decode(record["credential_id"])
    uv_req = (
        UserVerificationRequirement.REQUIRED
        if record.get("uv")
        else UserVerificationRequirement.DISCOURAGED
    )

    def _sign(raw_challenge: bytes, challenge_b64: str):
        options = PublicKeyCredentialRequestOptions(
            challenge=raw_challenge,
            rp_id=RP_ID,
            allow_credentials=[
                PublicKeyCredentialDescriptor(
                    type=PublicKeyCredentialType.PUBLIC_KEY,
                    id=cred_id,
                )
            ],
            user_verification=uv_req,
            timeout=5000,
        )
        try:
            result = client.get_assertion(options).get_response(0)
        except ApprovalLost:
            raise
        except Exception as e:
            raise ApprovalLost(str(e))
        if bytes(result.response.client_data) != client_data_json(challenge_b64):
            raise ApprovalLost("client data mismatch")
        return bytes(result.response.authenticator_data), bytes(
            result.response.signature
        )

    return _sign


# ========
# Commands
# ========


def cmd_enroll(args, flipper: Flipper | None = None):
    from fido2.webauthn import (
        AuthenticatorSelectionCriteria,
        PublicKeyCredentialCreationOptions,
        PublicKeyCredentialParameters,
        PublicKeyCredentialRpEntity,
        PublicKeyCredentialType,
        PublicKeyCredentialUserEntity,
        ResidentKeyRequirement,
        UserVerificationRequirement,
    )

    owns_flipper = flipper is None
    if flipper is None:
        flipper = Flipper(args.port)
    try:
        info = flipper.info()
        if info.get("locked") == "1":
            raise Fail("Unlock the Flipper with its PIN first, then enroll.")
        if store_path(info["uid"]).exists():
            raise Fail(
                f"This computer already has a key for Flipper {info['uid']}. Run `forget` first."
            )

        client, kind = make_client()
        options = PublicKeyCredentialCreationOptions(
            rp=PublicKeyCredentialRpEntity(id=RP_ID, name="Flipware host sign-in"),
            user=PublicKeyCredentialUserEntity(
                id=bytes.fromhex(info["uid"]), name=f"flipper-{info['uid']}"
            ),
            challenge=os.urandom(
                32
            ),  # no attestation is checked: the Flipper's on-device prompt is the trust step
            pub_key_cred_params=[
                PublicKeyCredentialParameters(
                    type=PublicKeyCredentialType.PUBLIC_KEY, alg=-7
                )
            ],
            authenticator_selection=AuthenticatorSelectionCriteria(
                resident_key=ResidentKeyRequirement.DISCOURAGED,
                user_verification=UserVerificationRequirement.PREFERRED,
            ),
            timeout=60000,
        )
        print("Approve the new credential on this computer...")
        reg = client.make_credential(options)
        auth_data = reg.response.attestation_object.auth_data
        check_device_bound(auth_data.flags)
        cred = auth_data.credential_data
        pub = cose_to_uncompressed(cred.public_key)
        fp = fingerprint(pub)
        uv = 1 if (auth_data.flags & FLAG_UV) else 0
        if getattr(args, "require_uv", False):
            uv = 1

        label = sanitize_label(
            getattr(args, "label", None) or platform.node() or "computer"
        )
        print(f"Fingerprint: {grouped(fp)}")
        print(
            "Check that the Flipper shows the same fingerprint, then hold OK on it (Back cancels)."
        )
        replies = flipper.command(
            f"hostauth enroll {pub.hex()} {uv} {label}", timeout=75
        )
        ok = next((f for k, w, f in replies if k == "ok"), None)
        if not ok or ok.get("fp") != fp:
            raise Fail("Enrollment failed: " + error_text(replies))
        store_save(
            info["uid"],
            {
                "version": 2,
                "uid": info["uid"],
                "label": label,
                "fingerprint": fp,
                "credential_id": b64url(cred.credential_id),
                "uv": uv,
                "client": kind,
            },
        )
        print(
            f"Enrolled with Flipper {info['uid']} ({'user verification' if uv else 'touch only'} on every unlock)."
        )
        if info.get("pin") != "1":
            print(
                "Note: this Flipper has no PIN set, so there is nothing to unlock yet."
            )
    finally:
        if owns_flipper:
            flipper.close()


def assertion_to_response(
    auth_data_bytes: bytes, signature: bytes, client_data: bytes, challenge_b64: str
):
    """Check what the authenticator returned and format the Flipper's `response` line."""
    if bytes(client_data) != client_data_json(challenge_b64):
        raise Fail("The client data changed on the way; not sending it.")
    if len(auth_data_bytes) != 37:
        raise Fail(
            "The authenticator returned extensions; the Flipper only takes plain 37-byte authenticator data."
        )
    check_device_bound(auth_data_bytes[32])
    if not (auth_data_bytes[32] & FLAG_UP):
        raise Fail("The authenticator did not confirm user presence.")
    return f"hostauth response {auth_data_bytes.hex()} {signature.hex()}"


def unlock_device(port=None, use_grant: bool = True) -> bool:
    from fido2.webauthn import (
        PublicKeyCredentialDescriptor,
        PublicKeyCredentialRequestOptions,
        PublicKeyCredentialType,
        UserVerificationRequirement,
    )

    with Flipper(port) as flipper:
        info = flipper.info()
        if info.get("locked") != "1":
            print(f"Flipper {info['uid']} is already unlocked.")
            return True
        record = store_load(info["uid"])

        replies = flipper.command("hostauth challenge")
        ch = next((f for k, w, f in replies if k == "challenge"), None)
        if not ch:
            raise Fail("No challenge: " + error_text(replies))
        try:
            raw = b64url_decode(ch.get("challenge", ""))
        except ValueError:
            raw = b""
        binding = parse_binding(raw)
        # Only sign unlock challenges for the Flipper this credential was enrolled with
        if (
            ch.get("v") != PROTOCOL
            or ch.get("rp") != RP_ID
            or not binding
            or binding["action"] != 1
            or binding["uid"] != info["uid"]
            or record["uid"] != info["uid"]
        ):
            raise Fail("Unexpected challenge from the Flipper; not signing it.")

        granted = None
        if use_grant:
            status_kind, payload = GrantClient.sign(ch["challenge"])
            if status_kind == "signed":
                granted = payload
                print("Using the active grant.")
            elif status_kind == "refused":
                print(
                    f"The active grant did not sign ({payload}); falling back to interactive approval."
                )

        if granted is not None:
            auth_data_bytes, sig_bytes = granted
            cd_bytes = client_data_json(ch["challenge"])
        else:
            client, _ = make_client(interactive=True)
            options = PublicKeyCredentialRequestOptions(
                challenge=raw,
                rp_id=RP_ID,
                allow_credentials=[
                    PublicKeyCredentialDescriptor(
                        type=PublicKeyCredentialType.PUBLIC_KEY,
                        id=b64url_decode(record["credential_id"]),
                    )
                ],
                user_verification=(
                    UserVerificationRequirement.REQUIRED
                    if record.get("uv")
                    else UserVerificationRequirement.DISCOURAGED
                ),
                timeout=25000,  # inside the Flipper's 30 s challenge lifetime
            )
            print("Approve the sign-in on this computer...")
            result = client.get_assertion(options).get_response(0)
            auth_data_bytes = bytes(result.response.authenticator_data)
            sig_bytes = bytes(result.response.signature)
            cd_bytes = bytes(result.response.client_data)

        line = assertion_to_response(
            auth_data_bytes, sig_bytes, cd_bytes, ch["challenge"]
        )
        try:
            replies = flipper.command(line, timeout=10)
        except Fail:
            replies = []
        if any(k == "ok" for k, w, f in replies):
            print(f"Flipper {info['uid']} unlocked.")
            return True
        if any(k == "error" for k, w, f in replies):
            raise Fail("Sign-in refused: " + error_text(replies))
        flipper.sync()  # unlocking restarts the shell
        if flipper.info().get("locked") == "1":
            raise Fail("Sign-in did not go through.")
        print(f"Flipper {info['uid']} unlocked.")
        return True


def cmd_unlock(args):
    unlock_device(args.port, use_grant=not getattr(args, "no_grant", False))


def service_log_path() -> Path:
    return store_dir() / "service.log"


def watch_pid_path() -> Path:
    return store_dir() / "watch.pid"


def _ensure_private_dir(path: Path) -> None:
    path.mkdir(parents=True, exist_ok=True)
    try:
        os.chmod(path, 0o700)
    except OSError:
        pass


def _ensure_private_file(path: Path) -> None:
    _ensure_private_dir(path.parent)
    flags = os.O_WRONLY | os.O_CREAT | os.O_APPEND
    fd = os.open(path, flags, 0o600)
    os.close(fd)
    try:
        os.chmod(path, 0o600)
    except OSError:
        pass


def _write_watch_pid(pid_path: Path) -> None:
    try:
        _ensure_private_dir(pid_path.parent)
        fd = os.open(pid_path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
        try:
            os.write(fd, f"{os.getpid()}\n".encode())
        finally:
            os.close(fd)
    except OSError:
        pass


def _clear_watch_pid(pid_path: Path) -> None:
    try:
        if pid_path.exists() and pid_path.read_text().strip() == str(os.getpid()):
            pid_path.unlink()
    except OSError:
        pass


def cmd_watch(args):
    log_file_arg = getattr(args, "log_file", None)
    log_handle = None
    prev_stdout, prev_stderr = sys.stdout, sys.stderr
    pid_path = watch_pid_path()
    try:
        if log_file_arg:
            log_path = Path(log_file_arg)
            _ensure_private_file(log_path)
            log_handle = open(log_path, "a", encoding="utf-8", buffering=1)
            sys.stdout = log_handle
            sys.stderr = log_handle
        _write_watch_pid(pid_path)
        print("Watching for locked Flipper devices. Ctrl-C to stop.", flush=True)
        seen: set[str] = set()
        use_grant = not getattr(args, "no_grant", False)
        while True:
            current = set(flipper_ports())
            ports = {args.port} if args.port else current
            for path in sorted(ports - seen):
                try:
                    unlock_device(path, use_grant=use_grant)
                except Exception as e:
                    print(f"{path}: {e}", flush=True)
            seen = ports & set(flipper_ports())
            time.sleep(WATCH_POLL_SECONDS)
    except KeyboardInterrupt:
        return
    finally:
        _clear_watch_pid(pid_path)
        if log_handle is not None:
            sys.stdout = prev_stdout
            sys.stderr = prev_stderr
            log_handle.close()


def _self_command_prefix() -> list[str]:
    if getattr(sys, "frozen", False):
        return [os.path.abspath(sys.executable)]
    return [os.path.abspath(sys.executable), os.path.abspath(__file__)]


# ============================
# Per-user background services
# ============================


def _refuse_root_service() -> None:
    if hasattr(os, "geteuid") and os.geteuid() == 0:
        raise Fail(
            "Refusing to install a background service as root. "
            "Run `flipware-auth service install` as your normal desktop user so "
            "FIDO2 prompts and per-user USB access work in your desktop session."
        )


def _find_bundled_udev_rules() -> Path | None:
    candidates = []
    if getattr(sys, "frozen", False):
        candidates.append(Path(sys.executable).resolve().parent / UDEV_RULES_FILENAME)
    candidates.append(Path(__file__).resolve().parent / UDEV_RULES_FILENAME)
    candidates.append(Path.cwd() / UDEV_RULES_FILENAME)
    for c in candidates:
        if c.is_file():
            return c
    return None


def linux_udev_rules_installed() -> bool:
    return UDEV_RULES_PATH.exists()


def linux_udev_install_instructions() -> str:
    bundled = _find_bundled_udev_rules()
    src = str(bundled) if bundled is not None else UDEV_RULES_FILENAME
    return (
        f"Missing Linux udev rules at {UDEV_RULES_PATH}.\n"
        "Install them so Flipper Zero USB serial and FIDO2 security keys work without root:\n"
        f"  sudo cp {src} /etc/udev/rules.d/\n"
        "  sudo udevadm control --reload-rules && sudo udevadm trigger\n"
        "Then unplug and replug your Flipper Zero and FIDO2 security key."
    )


def linux_systemd_unit_path() -> Path:
    base = Path(os.environ.get("XDG_CONFIG_HOME", Path.home() / ".config"))
    return base / "systemd" / "user" / SYSTEMD_SERVICE_NAME


def _systemd_quote(arg: str) -> str:
    if not arg or any(ch.isspace() or ch in '"\\' for ch in arg):
        escaped = arg.replace("\\", "\\\\").replace('"', '\\"')
        return f'"{escaped}"'
    return arg


def _watch_service_command(args, log_path: Path) -> list[str]:
    cmd = _self_command_prefix() + ["watch", "--log-file", str(log_path)]
    if getattr(args, "port", None):
        cmd += ["--port", args.port]
    if getattr(args, "no_grant", False):
        cmd.append("--no-grant")
    return cmd


def render_systemd_unit(exec_args: list[str]) -> str:
    exec_start = " ".join(_systemd_quote(a) for a in exec_args)
    return (
        "[Unit]\n"
        "Description=Flipware Host Sign-In USB Watcher\n"
        "After=graphical-session.target\n"
        "\n"
        "[Service]\n"
        "Type=simple\n"
        f"ExecStart={exec_start}\n"
        "Restart=on-failure\n"
        "RestartSec=3\n"
        "UMask=0077\n"
        "\n"
        "[Install]\n"
        "WantedBy=default.target\n"
    )


def _run_service_cmd(
    cmd: list[str], timeout: float = 30.0
) -> subprocess.CompletedProcess:
    try:
        return subprocess.run(
            cmd,
            stdin=subprocess.DEVNULL,
            text=True,
            capture_output=True,
            timeout=timeout,
            check=False,
        )
    except FileNotFoundError:
        raise Fail(f"Required system tool not found: {cmd[0]}")
    except subprocess.TimeoutExpired:
        raise Fail(f"Command timed out: {' '.join(cmd)}")


def linux_service_install(args) -> dict:
    _refuse_root_service()
    log_path = service_log_path()
    _ensure_private_file(log_path)

    unit_path = linux_systemd_unit_path()
    unit_path.parent.mkdir(parents=True, exist_ok=True)
    exec_args = _watch_service_command(args, log_path)
    unit_path.write_text(render_systemd_unit(exec_args), encoding="utf-8")

    reload_res = _run_service_cmd(["systemctl", "--user", "daemon-reload"])
    if reload_res.returncode != 0:
        detail = (reload_res.stderr or reload_res.stdout or "").strip()
        raise Fail(f"systemctl --user daemon-reload failed: {detail}")

    enable_res = _run_service_cmd(
        ["systemctl", "--user", "enable", "--now", SYSTEMD_SERVICE_NAME]
    )
    if enable_res.returncode != 0:
        detail = (enable_res.stderr or enable_res.stdout or "").strip()
        raise Fail(f"systemctl --user enable --now failed: {detail}")

    # Restart cleanly if the unit was already active so an upgraded/moved binary takes effect.
    _run_service_cmd(["systemctl", "--user", "restart", SYSTEMD_SERVICE_NAME])

    status = linux_service_status()
    print(f"Installed systemd user service at {unit_path}.")
    _print_service_status(status)
    if not status.get("udev_installed", True):
        print()
        print(linux_udev_install_instructions())
    return status


def linux_service_uninstall(args) -> None:
    _refuse_root_service()
    unit_path = linux_systemd_unit_path()
    if shutil.which("systemctl"):
        _run_service_cmd(
            ["systemctl", "--user", "disable", "--now", SYSTEMD_SERVICE_NAME]
        )
    if unit_path.exists():
        unit_path.unlink()
    if shutil.which("systemctl"):
        _run_service_cmd(["systemctl", "--user", "daemon-reload"])
    print(f"Stopped and removed systemd user service ({unit_path}).")


def linux_service_status() -> dict:
    unit_path = linux_systemd_unit_path()
    log_path = service_log_path()
    udev_ok = linux_udev_rules_installed()
    if not unit_path.exists():
        return {
            "state": "not-installed",
            "pid": None,
            "service_file": str(unit_path),
            "log_file": str(log_path),
            "backend": "systemd-user",
            "udev_installed": udev_ok,
        }

    state = "stopped"
    pid = None
    if shutil.which("systemctl"):
        active_res = _run_service_cmd(
            ["systemctl", "--user", "is-active", SYSTEMD_SERVICE_NAME]
        )
        if active_res.returncode == 0 and active_res.stdout.strip() == "active":
            state = "active"
            pid_res = _run_service_cmd(
                [
                    "systemctl",
                    "--user",
                    "show",
                    "-p",
                    "MainPID",
                    "--value",
                    SYSTEMD_SERVICE_NAME,
                ]
            )
            if pid_res.returncode == 0:
                try:
                    parsed = int(pid_res.stdout.strip())
                    if parsed > 0:
                        pid = parsed
                except ValueError:
                    pass
    return {
        "state": state,
        "pid": pid,
        "service_file": str(unit_path),
        "log_file": str(log_path),
        "backend": "systemd-user",
        "udev_installed": udev_ok,
    }


def windows_launcher_path() -> Path:
    return store_dir() / "launch-watch.vbs"


def windows_startup_path() -> Path:
    base = Path(os.environ.get("APPDATA", Path.home()))
    return (
        base
        / "Microsoft"
        / "Windows"
        / "Start Menu"
        / "Programs"
        / "Startup"
        / WINDOWS_STARTUP_SCRIPT_NAME
    )


def _windows_quote_arg(arg: str) -> str:
    if not arg or any(ch in arg for ch in ' \t"'):
        return '"' + arg.replace('"', '\\"') + '"'
    return arg


def render_windows_vbs_launcher(exec_args: list[str]) -> str:
    cmd_line = " ".join(_windows_quote_arg(a) for a in exec_args)
    escaped = cmd_line.replace('"', '""')
    return (
        'Set WshShell = CreateObject("WScript.Shell")\r\n'
        f'WshShell.Run "{escaped}", 0, False\r\n'
    )


def _is_pid_running(pid: int) -> bool:
    if pid <= 0:
        return False
    if platform.system() == "Windows":
        res = _run_service_cmd(
            ["tasklist", "/FI", f"PID eq {pid}", "/NH", "/FO", "CSV"]
        )
        return res.returncode == 0 and f'"{pid}"' in (res.stdout or "")
    try:
        os.kill(pid, 0)
        return True
    except OSError:
        return False


def _read_running_watch_pid() -> int | None:
    pid_path = watch_pid_path()
    if not pid_path.exists():
        return None
    try:
        pid = int(pid_path.read_text().strip())
    except (OSError, ValueError):
        return None
    if _is_pid_running(pid):
        return pid
    return None


def _stop_watch_pid() -> None:
    pid_path = watch_pid_path()
    pid = _read_running_watch_pid()
    if pid is not None:
        if platform.system() == "Windows":
            _run_service_cmd(["taskkill", "/PID", str(pid), "/F"])
        else:
            try:
                os.kill(pid, signal.SIGTERM)
            except OSError:
                pass
    try:
        pid_path.unlink()
    except OSError:
        pass


def windows_service_install(args) -> dict:
    log_path = service_log_path()
    _ensure_private_file(log_path)

    exec_args = _watch_service_command(args, log_path)
    vbs_content = render_windows_vbs_launcher(exec_args)
    launcher = windows_launcher_path()
    launcher.write_text(vbs_content, encoding="utf-8")

    # Stop any previous watcher before reinstalling to prevent duplicates.
    _run_service_cmd(["schtasks", "/End", "/TN", WINDOWS_TASK_NAME])
    _stop_watch_pid()

    task_cmd = f'wscript.exe //B //NoLogo "{launcher}"'
    create_res = _run_service_cmd(
        [
            "schtasks",
            "/Create",
            "/F",
            "/SC",
            "ONLOGON",
            "/IT",
            "/RL",
            "LIMITED",
            "/TN",
            WINDOWS_TASK_NAME,
            "/TR",
            task_cmd,
        ]
    )

    startup = windows_startup_path()
    if create_res.returncode == 0:
        try:
            if startup.exists():
                startup.unlink()
        except OSError:
            pass
        _run_service_cmd(["schtasks", "/Run", "/TN", WINDOWS_TASK_NAME])
        status = windows_service_status()
        print(
            f"Installed Windows logon Task Scheduler task '{WINDOWS_TASK_NAME}' "
            f"(launcher: {launcher})."
        )
        _print_service_status(status)
        return status

    # Fallback: per-user Startup folder launcher when Task Scheduler access is restricted.
    startup.parent.mkdir(parents=True, exist_ok=True)
    startup.write_text(vbs_content, encoding="utf-8")
    popen_kwargs = {
        "stdin": subprocess.DEVNULL,
        "stdout": subprocess.DEVNULL,
        "stderr": subprocess.DEVNULL,
    }
    if platform.system() == "Windows":
        popen_kwargs["creationflags"] = getattr(
            subprocess, "DETACHED_PROCESS", 0
        ) | getattr(subprocess, "CREATE_NO_WINDOW", 0)
    subprocess.Popen(["wscript.exe", "//B", "//NoLogo", str(startup)], **popen_kwargs)

    status = windows_service_status()
    print(
        f"Task Scheduler access was restricted; installed per-user Startup launcher at {startup}."
    )
    _print_service_status(status)
    return status


def windows_service_uninstall(args) -> None:
    _run_service_cmd(["schtasks", "/End", "/TN", WINDOWS_TASK_NAME])
    _run_service_cmd(["schtasks", "/Delete", "/TN", WINDOWS_TASK_NAME, "/F"])
    _stop_watch_pid()
    for p in (windows_startup_path(), windows_launcher_path()):
        try:
            if p.exists():
                p.unlink()
        except OSError:
            pass
    print(f"Stopped and removed Windows background service ('{WINDOWS_TASK_NAME}').")


def windows_service_status() -> dict:
    log_path = service_log_path()
    pid = _read_running_watch_pid()

    query_res = _run_service_cmd(
        ["schtasks", "/Query", "/TN", WINDOWS_TASK_NAME, "/FO", "LIST", "/V"]
    )
    if query_res.returncode == 0:
        task_running = any(
            line.strip().lower().startswith("status:") and "running" in line.lower()
            for line in (query_res.stdout or "").splitlines()
        )
        state = "active" if (task_running or pid is not None) else "stopped"
        return {
            "state": state,
            "pid": pid,
            "service_file": f"Task Scheduler: {WINDOWS_TASK_NAME} ({windows_launcher_path()})",
            "log_file": str(log_path),
            "backend": "windows-task-scheduler",
        }

    startup = windows_startup_path()
    if startup.exists():
        return {
            "state": "active" if pid is not None else "stopped",
            "pid": pid,
            "service_file": str(startup),
            "log_file": str(log_path),
            "backend": "windows-startup-folder",
        }

    return {
        "state": "not-installed",
        "pid": None,
        "service_file": f"Task Scheduler: {WINDOWS_TASK_NAME}",
        "log_file": str(log_path),
        "backend": "windows-task-scheduler",
    }


def _print_service_status(info: dict) -> None:
    state = info["state"]
    if state == "active":
        pid_note = f", pid {info['pid']}" if info.get("pid") else ""
        print(f"Service: active (running{pid_note})")
    elif state == "stopped":
        print("Service: stopped")
    else:
        print("Service: not installed")
    print(f"Backend: {info['backend']}")
    print(f"Service file: {info['service_file']}")
    print(f"Log: {info['log_file']}")
    if "udev_installed" in info:
        print(
            f"Linux udev rules ({UDEV_RULES_PATH}): "
            f"{'installed' if info['udev_installed'] else 'missing'}"
        )


def service_install(args) -> dict:
    sys_name = platform.system()
    if sys_name == "Linux":
        return linux_service_install(args)
    if sys_name == "Windows":
        return windows_service_install(args)
    raise Fail(
        f"`service install` in this Python CLI supports Linux and Windows (detected {sys_name})."
    )


def service_uninstall(args) -> None:
    sys_name = platform.system()
    if sys_name == "Linux":
        linux_service_uninstall(args)
        return
    if sys_name == "Windows":
        windows_service_uninstall(args)
        return
    raise Fail(
        f"`service uninstall` in this Python CLI supports Linux and Windows (detected {sys_name})."
    )


def service_status() -> dict:
    sys_name = platform.system()
    if sys_name == "Linux":
        return linux_service_status()
    if sys_name == "Windows":
        return windows_service_status()
    raise Fail(
        f"`service status` in this Python CLI supports Linux and Windows (detected {sys_name})."
    )


def cmd_service(args):
    action = getattr(args, "service_cmd", None)
    if action == "install":
        service_install(args)
    elif action == "uninstall":
        service_uninstall(args)
    elif action == "status":
        status = service_status()
        _print_service_status(status)
        if status.get("udev_installed") is False:
            print()
            print(linux_udev_install_instructions())
    else:
        raise Fail(
            "Unknown service subcommand. Use `service install`, `service status`, or `service uninstall`."
        )


def cmd_setup(args):
    _refuse_root_service()
    print("1/4 Running self-test...")
    cmd_selftest(args)

    print("2/4 Checking platform prerequisites...")
    sys_name = platform.system()
    if sys_name == "Linux":
        if linux_udev_rules_installed():
            print(f"Linux udev rules found at {UDEV_RULES_PATH}.")
        else:
            print("Warning: " + linux_udev_install_instructions())
    elif sys_name == "Windows":
        try:
            from fido2.client.windows import WindowsClient

            if WindowsClient.is_available():
                print(
                    "Windows WebAuthn API (Windows Hello / security keys) is available."
                )
            else:
                print(
                    "Note: Windows WebAuthn API is unavailable; will use a USB FIDO2 security key."
                )
        except Exception:
            print("Note: will check for a FIDO2 authenticator during enrollment.")
    else:
        print(f"Platform: {sys_name}")

    print("3/4 Checking Flipper Zero enrollment...")
    with Flipper(args.port) as flipper:
        info = flipper.info()
        local_path = store_path(info["uid"])
        if local_path.exists():
            if info.get("locked") == "1":
                raise Fail(
                    f"Flipper {info['uid']} is locked; unlock it with its PIN first so active enrollment can be verified, then run `flipware-auth setup` again."
                )
            if info.get("status") == "error":
                raise Fail(
                    f"Flipper {info['uid']} reported a key storage or integrity error; keeping the local record. Clear enrolled computers on the Flipper (or run `flipware-auth revoke-all`), then run `flipware-auth setup` again."
                )
            rec = store_load(info["uid"])
            if rec.get("fingerprint") in info.get("fps", []):
                print(
                    f"Flipper {info['uid']} is already enrolled on this computer; skipping enrollment."
                )
            else:
                print(
                    f"Local key for Flipper {info['uid']} is no longer enrolled on the Flipper; removing stale local record and re-enrolling..."
                )
                local_path.unlink()
                cmd_enroll(args, flipper=flipper)
        else:
            if info.get("locked") == "1":
                raise Fail(
                    f"Unlock Flipper {info['uid']} with its PIN first, then run `flipware-auth setup` again."
                )
            cmd_enroll(args, flipper=flipper)

    print("4/4 Installing background service...")
    service_install(args)
    print(
        "Setup complete. Plugging in a locked Flipper Zero will trigger unlock automatically, "
        "even after closing the terminal or restarting."
    )


def cmd_grant(args):
    hours = validate_grant_hours(
        args.hours if args.hours is not None else GRANT_DEFAULT_HOURS
    )
    max_unlocks = validate_max_unlocks(
        args.max_unlocks if args.max_unlocks is not None else GRANT_DEFAULT_MAX_UNLOCKS
    )
    uid = resolve_grant_uid(args.uid)
    store_load(uid)
    if GrantClient.status() is not None:
        raise Fail(
            "A grant is already active. Run `flipware-auth revoke-grant` first to replace it."
        )

    if platform.system() == "Linux":
        print(
            "Note: hardware FIDO2 security keys on Linux enforce physical touch (user presence) "
            "per assertion in hardware. `grant` never bypasses user presence and will fail closed "
            "if the security key requires fresh touch or PIN.",
            flush=True,
        )

    cmd = _self_command_prefix() + [
        "grant-serve",
        "--hours",
        str(hours),
        "--uid",
        uid,
        "--max-unlocks",
        str(max_unlocks),
    ]
    popen_kwargs = {
        "stdin": subprocess.DEVNULL,
        "stdout": subprocess.PIPE,
        "stderr": subprocess.DEVNULL,
        "text": True,
    }
    if platform.system() == "Windows":
        popen_kwargs["creationflags"] = getattr(
            subprocess, "DETACHED_PROCESS", 0
        ) | getattr(subprocess, "CREATE_NO_WINDOW", 0)
    else:
        popen_kwargs["start_new_session"] = True

    proc = subprocess.Popen(cmd, **popen_kwargs)
    try:
        line = proc.stdout.readline() if proc.stdout else ""
    except Exception:
        proc.terminate()
        raise
    finally:
        if proc.stdout:
            proc.stdout.close()

    text = line.strip()
    if not text:
        proc.terminate()
        raise Fail(
            "The grant did not start (no answer from background helper). Nothing is granted."
        )
    if text.startswith("ready "):
        try:
            seconds = int(text[6:])
        except ValueError:
            seconds = int(hours * 3600)
        print(
            f"Grant active for Flipper {uid} ({format_duration(seconds)}, up to {max_unlocks} unlock(s))."
        )
        print("End it early with `flipware-auth revoke-grant`.")
    else:
        msg = text[6:] if text.startswith("error ") else text
        raise Fail(msg)


def cmd_grant_serve(args):
    def report(line: str):
        sys.stdout.write(line.replace("\n", " ") + "\n")
        sys.stdout.flush()

    stop_flag = [False]

    def _on_signal(_sig, _frame):
        stop_flag[0] = True

    signal.signal(signal.SIGTERM, _on_signal)
    signal.signal(signal.SIGINT, _on_signal)
    if hasattr(signal, "SIGHUP"):
        signal.signal(signal.SIGHUP, signal.SIG_IGN)
    if hasattr(os, "umask"):
        os.umask(0o077)

    try:
        hours = validate_grant_hours(
            args.hours if args.hours is not None else GRANT_DEFAULT_HOURS
        )
        max_unlocks = validate_max_unlocks(
            args.max_unlocks
            if args.max_unlocks is not None
            else GRANT_DEFAULT_MAX_UNLOCKS
        )
        uid = resolve_grant_uid(args.uid)
        record = store_load(uid)
        if GrantClient.status() is not None:
            raise Fail(
                "A grant is already active. Run `flipware-auth revoke-grant` first to replace it."
            )
        client, kind = make_client(interactive=False)
        signer = _make_fido2_grant_signer(client, record)
        seconds = int(hours * 3600)
        server = GrantServer(
            record=record,
            deadline=time.monotonic() + hours * 3600.0,
            max_unlocks=max_unlocks,
            signer=signer,
        )
        grant_log(
            f"started uid={uid} hours={hours} max-unlocks={max_unlocks} client={kind} pid={os.getpid()}"
        )
        report(f"ready {seconds}")
        try:
            devnull = os.open(os.devnull, os.O_RDWR)
            os.dup2(devnull, 0)
            os.dup2(devnull, 1)
            os.dup2(devnull, 2)
            os.close(devnull)
        except OSError:
            pass

        if platform.system() == "Windows":
            _run_windows_grant_server(server, grant_pipe_name(), stop_flag)
        else:
            _run_unix_grant_server(server, grant_socket_path(), stop_flag)

        reason = (
            "revoked or approval lost"
            if server.revoked
            else ("signal" if stop_flag[0] else "time is up")
        )
        grant_log(f"ended ({reason})")
    except Exception as e:
        report(f"error {e}")
        sys.exit(1)


def cmd_revoke_grant(args):
    if GrantClient.revoke():
        print("Grant revoked. Unlocking requires fresh approval again.")
    else:
        print("No grant was active.")


def cmd_status(args):
    with Flipper(args.port) as flipper:
        info = flipper.info()
        print(
            f"Flipper {info['uid']}: {'locked' if info.get('locked') == '1' else 'unlocked'}, "
            f"PIN {'set' if info.get('pin') == '1' else 'not set'}, {info.get('keys')} computer(s) enrolled"
        )
        if store_path(info["uid"]).exists():
            rec = store_load(info["uid"])
            enrolled = (
                "unknown while locked"
                if info.get("locked") == "1"
                else ("yes" if rec["fingerprint"] in info["fps"] else "no")
            )
            print(
                f"This computer: {grouped(rec['fingerprint'])} via {rec.get('client')}, enrolled on the Flipper: {enrolled}"
            )
        else:
            print("This computer has no key for it.")
    grant = GrantClient.status()
    if grant:
        print(
            f"Unlock grant: active for Flipper {grant['uid']}, "
            f"{format_duration(grant['seconds'])} left, {grant['unlocks_left']} unlock(s) left."
        )
    else:
        print("Unlock grant: none (every unlock requires fresh approval).")


def cmd_forget(args):
    GrantClient.revoke()
    if args.local_only:
        # Lost Flipper, or its key list was already reset: just drop the local record.
        # The credential itself lives in the authenticator; remove it there too
        # (Windows: Settings > Accounts > Passkeys; security key: its manager app).
        uid = validate_uid(args.uid) if args.uid is not None else None
        removed = 0
        for p in store_dir().glob("*.json") if store_dir().exists() else []:
            if uid is None or p.stem == uid:
                p.unlink()
                removed += 1
        print(f"Deleted {removed} local record(s).")
        return
    with Flipper(args.port) as flipper:
        info = flipper.info()
        if info.get("locked") == "1":
            raise Fail("Unlock the Flipper first (or use --local-only).")
        rec = store_load(info["uid"])
        replies = flipper.command(f"hostauth revoke {rec['fingerprint']}")
    revoked_ok = any(k == "ok" for k, w, f in replies)
    already_revoked = any(
        k == "error" and w and w[0] in ("not-found", "no-keys") for k, w, f in replies
    )
    if not revoked_ok and not already_revoked:
        raise Fail(
            "The Flipper did not revoke the key ("
            + error_text(replies)
            + "); the local record was kept."
        )
    store_path(info["uid"]).unlink()
    if already_revoked and not revoked_ok:
        print(
            f"Key was already revoked on Flipper {info['uid']}; deleted the stale local record."
        )
    else:
        print(
            f"Revoked on the Flipper and deleted the local record for Flipper {info['uid']}."
        )


def cmd_revoke_all(args):
    flipper = Flipper(args.port)
    info = flipper.info()
    if info.get("locked") == "1":
        raise Fail("Unlock the Flipper first.")
    replies = flipper.command("hostauth revoke all")
    if not any(k == "ok" for k, w, f in replies):
        raise Fail("Revoke failed: " + error_text(replies))
    GrantClient.revoke()
    try:
        store_path(info["uid"]).unlink()
    except FileNotFoundError:
        pass
    print(f"Every computer was revoked on Flipper {info['uid']}.")


def cmd_selftest(args):
    """Checks the formatting against an independent software signer (no authenticator)."""
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec
    from fido2.webauthn import CollectedClientData

    for _ in range(50):
        uid = os.urandom(8)
        raw = TAG + bytes([1, 8]) + uid + struct.pack(">II", 7, 9) + os.urandom(32)
        ch = b64url(raw)
        b = parse_binding(b64url_decode(ch))
        assert b and b["uid"] == uid.hex() and b["epoch"] == 7 and b["counter"] == 9
        assert bytes(
            CollectedClientData.create(
                type="webauthn.get", challenge=raw, origin=ORIGIN
            )
        ) == client_data_json(ch)
        key = ec.generate_private_key(ec.SECP256R1())
        ad = (
            hashlib.sha256(RP_ID.encode()).digest()
            + bytes([FLAG_UP | FLAG_UV])
            + struct.pack(">I", 3)
        )
        cd = client_data_json(ch)
        sig = key.sign(ad + hashlib.sha256(cd).digest(), ec.ECDSA(hashes.SHA256()))
        line = assertion_to_response(ad, sig, cd, ch)
        _, _, ad_hex, sig_hex = line.split(" ")
        key.public_key().verify(
            bytes.fromhex(sig_hex),
            bytes.fromhex(ad_hex) + hashlib.sha256(client_data_json(ch)).digest(),
            ec.ECDSA(hashes.SHA256()),
        )
        pub = key.public_key().public_bytes(
            serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint
        )
        assert (
            cose_to_uncompressed({1: 2, 3: -7, -1: 1, -2: pub[1:33], -3: pub[33:]})
            == pub
        )
    for bad in (ad[:32] + bytes([FLAG_UV]) + ad[33:],):
        try:
            assertion_to_response(bad, sig, cd, ch)
            raise AssertionError("accepted an assertion without UP")
        except Fail:
            pass
    for bad_flag in (FLAG_UP | FLAG_BE, FLAG_UP | FLAG_BS, FLAG_UP | FLAG_BE | FLAG_BS):
        try:
            check_device_bound(bad_flag)
            raise AssertionError("accepted a synced credential")
        except Fail:
            pass
    for bad_hours in (0.0, -1.0, 2.1, float("nan"), float("inf")):
        try:
            validate_grant_hours(bad_hours)
            raise AssertionError(f"accepted out-of-range grant hours {bad_hours}")
        except Fail:
            pass
    assert validate_grant_hours(1.0) == 1.0
    assert validate_grant_hours(2.0) == 2.0
    assert sanitize_label("  héllo\tworld  ") == "h?llo?world"
    assert len(sanitize_label("x" * 50)) == 29
    good_uid = "0123456789abcdef"
    assert validate_uid(good_uid) == good_uid
    good_path = store_path(good_uid)
    assert good_path.name == f"{good_uid}.json"
    assert good_path.resolve().parent == store_dir().resolve()
    for bad_uid in (
        "../canary",
        "/tmp/canary",
        "a/b",
        "0123456789ABCDEF",
        "0123456789abcde",
        "0123456789abcdef0",
        "0123456789abcdeg",
        "0123456789abcdef\n",
        "",
    ):
        for fn in (validate_uid, store_path):
            try:
                fn(bad_uid)
                raise AssertionError(f"{fn.__name__} accepted invalid UID {bad_uid!r}")
            except Fail:
                pass
    fake_flipper = Flipper.__new__(Flipper)
    fake_flipper.command = lambda _: [
        ("info", [], {"v": PROTOCOL, "rp": RP_ID, "uid": "../canary"})
    ]
    try:
        fake_flipper.info()
        raise AssertionError("Flipper.info accepted invalid UID")
    except Fail:
        pass
    print("selftest ok")


def main():
    p = argparse.ArgumentParser(
        prog="flipware-auth",
        description=__doc__.split("\n\n")[0],
    )
    p.add_argument(
        "--port", help="serial port of the Flipper (default: the only one found)"
    )
    sub = p.add_subparsers(dest="cmd", required=True)
    stp = sub.add_parser(
        "setup",
        help="guided setup: run selftest, check prerequisites, enroll if needed, and install background service",
    )
    stp.add_argument(
        "--label", help="computer label shown on the Flipper during enrollment"
    )
    stp.add_argument(
        "--require-uv",
        action="store_true",
        help="refuse unlocks without PIN/biometry on the authenticator",
    )
    stp.add_argument(
        "--no-grant",
        action="store_true",
        help="configure the background watcher to ignore active grants",
    )
    svc = sub.add_parser(
        "service",
        help="manage the per-user background watcher service (install, status, uninstall)",
    )
    svc_sub = svc.add_subparsers(dest="service_cmd", required=True)
    svc_install = svc_sub.add_parser(
        "install", help="install and start the per-user background watcher service"
    )
    svc_install.add_argument(
        "--no-grant",
        action="store_true",
        help="configure the background watcher to ignore active grants",
    )
    svc_sub.add_parser(
        "status", help="show background watcher service status and paths"
    )
    svc_sub.add_parser(
        "uninstall", help="stop and remove the per-user background watcher service"
    )
    e = sub.add_parser("enroll", help="Flipper unlocked; hold OK on it to confirm")
    e.add_argument("--label")
    e.add_argument(
        "--require-uv",
        action="store_true",
        help="refuse unlocks without PIN/biometry on the authenticator",
    )
    u = sub.add_parser("unlock", help="Flipper locked; approve on this computer")
    u.add_argument(
        "--no-grant",
        action="store_true",
        help="ignore an active grant and request fresh approval",
    )
    w = sub.add_parser(
        "watch", help="poll USB and unlock whenever a locked Flipper is plugged in"
    )
    w.add_argument(
        "--no-grant",
        action="store_true",
        help="ignore an active grant and request fresh approval",
    )
    w.add_argument(
        "--log-file",
        help=argparse.SUPPRESS,
    )
    g = sub.add_parser(
        "grant",
        help="start a timed unlock grant (at most 2 hours; fails closed if fresh user presence is required)",
    )
    g.add_argument(
        "--hours",
        type=float,
        default=GRANT_DEFAULT_HOURS,
        help=f"grant duration in hours (default {GRANT_DEFAULT_HOURS:g}, max {GRANT_MAX_HOURS:g})",
    )
    g.add_argument(
        "--uid", help="Flipper UID to grant (default: the only enrolled key)"
    )
    g.add_argument(
        "--max-unlocks",
        type=int,
        default=GRANT_DEFAULT_MAX_UNLOCKS,
        help=f"maximum number of unlocks (default {GRANT_DEFAULT_MAX_UNLOCKS})",
    )
    sub.add_parser("revoke-grant", help="end an active timed grant now")
    gs = sub.add_parser("grant-serve")
    gs.add_argument("--hours", type=float, default=GRANT_DEFAULT_HOURS)
    gs.add_argument("--uid")
    gs.add_argument("--max-unlocks", type=int, default=GRANT_DEFAULT_MAX_UNLOCKS)
    sub.add_parser("status", help="show Flipper lock, key, and grant status")
    f = sub.add_parser(
        "forget", help="revoke on the Flipper and delete the local record"
    )
    f.add_argument("--local-only", action="store_true")
    f.add_argument("--uid", help="with --local-only: only this Flipper's record")
    sub.add_parser("revoke-all", help="revoke every computer on the Flipper")
    sub.add_parser("selftest", help="check the message formatting (no hardware needed)")
    args = p.parse_args()
    try:
        {
            "setup": cmd_setup,
            "service": cmd_service,
            "enroll": cmd_enroll,
            "unlock": cmd_unlock,
            "watch": cmd_watch,
            "grant": cmd_grant,
            "revoke-grant": cmd_revoke_grant,
            "grant-serve": cmd_grant_serve,
            "status": cmd_status,
            "forget": cmd_forget,
            "revoke-all": cmd_revoke_all,
            "selftest": cmd_selftest,
        }[args.cmd](args)
    except Fail as e:
        print(e, file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()
