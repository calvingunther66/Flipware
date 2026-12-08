#!/usr/bin/env python3
"""Headless FlipperEmu RAM headroom and 50+ Sub-GHz capture check.

Measures Free heap size and Maximum heap block (via CLI `free`) across:
- Idle
- Idle + RPC screen stream (over BLE serial RPC)
- Sub-GHz menu
- Sub-GHz Read
- Sub-GHz Read + RPC screen stream
- NFC
- Bad KB
- External SD .fap app

Also injects >= 50 Sub-GHz signals over the virtual air (/machine/subghz rx)
while in Sub-GHz Read with RPC connected and verifies 0 crashes / reboots.
"""

import argparse
import json
import os
import pathlib
import re
import shutil
import sys
import time


DEFAULT_EMU_HOME = pathlib.Path("/Users/calvingunther/Developer/FlipDev/FlipperEmu")
EMU_HOME = pathlib.Path(os.environ.get("FLIPPEREMU_HOME", str(DEFAULT_EMU_HOME)))
sys.path.insert(0, str(EMU_HOME / "scripts"))

from files_check import Bench, CRASH  # noqa: E402
from fe_cli import FlipperCli, usb_endpoint  # noqa: E402
from fe_monitor import Monitor  # noqa: E402
import check_limit  # noqa: E402
import fe_ble  # noqa: E402
import fe_subghz  # noqa: E402


FREE_RE = re.compile(r"Free heap size:\s*(\d+)")
MAX_BLOCK_RE = re.compile(r"Maximum heap block:\s*(\d+)")
TOTAL_RE = re.compile(r"Total heap size:\s*(\d+)")

PB_GUI_START_SCREEN_STREAM = 20
PB_GUI_STOP_SCREEN_STREAM = 21
PB_GUI_SCREEN_FRAME = 22


def parse_free(output: str) -> dict:
    """Parse `free` CLI output into integer byte metrics."""
    free_m = FREE_RE.search(output)
    max_m = MAX_BLOCK_RE.search(output)
    total_m = TOTAL_RE.search(output)
    return {
        "free_heap": int(free_m.group(1)) if free_m else None,
        "max_block": int(max_m.group(1)) if max_m else None,
        "total_heap": int(total_m.group(1)) if total_m else None,
        "raw": output.strip(),
    }


def measure_free(cli: FlipperCli, settle_s: float = 0.8) -> dict:
    """Wait briefly for state to settle, then query CLI `free`."""
    time.sleep(settle_s)
    return parse_free(cli.run("free", timeout=20))


def wait_for_app_running(
    cli: FlipperCli, name_substr: str = "", timeout: float = 15.0
) -> bool:
    """Poll `loader info` until the requested app (or any app) is active."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        info = cli.run("loader info", timeout=15)
        low = info.lower()
        if 'application "' in low and "no application is running" not in low:
            if not name_substr or name_substr.lower() in low:
                return True
        time.sleep(0.3)
    return False


def close_app(cli: FlipperCli, mon: Monitor, timeout: float = 15.0) -> None:
    """Close any running app and wait until loader reports idle."""
    info = cli.run("loader info", timeout=15)
    if "no application is running" in info.lower():
        return
    cli.run("loader close", timeout=15)
    deadline = time.time() + timeout
    while time.time() < deadline:
        info = cli.run("loader info", timeout=15)
        if "no application is running" in info.lower():
            return
        mon.press("back")
        time.sleep(0.4)
    raise RuntimeError(f"Timed out closing active application: {info}")


def find_sd_fap(cli: FlipperCli) -> str | None:
    """Find an installed external .fap on the emulated SD card."""
    for folder in (
        "/ext/apps/GPIO",
        "/ext/apps/Infrared",
        "/ext/apps/RFID",
        "/ext/apps/iButton",
        "/ext/apps/USB",
        "/ext/apps/Tools",
        "/ext/apps",
    ):
        listing = cli.run(f"storage list {folder}", timeout=20)
        for line in listing.splitlines():
            m = re.search(r"\[F\]\s+(\S+\.fap)\b", line)
            if m:
                return f"{folder}/{m.group(1)}"
    return None


def drain_ble_frames(
    central: fe_ble.Central, rpc: fe_ble.Rpc, seconds: float = 0.5
) -> int:
    """Pump BLE central to drain unsolicited screen-stream frames and count them."""
    frames = 0
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        rpc._absorb(0.05)
        while True:
            got = fe_ble.pb.message(rpc.stream)
            if not got:
                break
            msg, rpc.stream = got
            if PB_GUI_SCREEN_FRAME in msg:
                frames += 1
    return frames


def enable_bluetooth(cli: FlipperCli, mon: Monitor) -> None:
    """Turn Bluetooth ON via Settings > Bluetooth so BLE RPC can connect."""
    close_app(cli, mon)
    cli.run('loader open "Bluetooth"', timeout=20)
    if wait_for_app_running(cli, "Bluetooth", timeout=10.0):
        time.sleep(1.2)
        mon.press("right")
        time.sleep(0.5)
        mon.press("back")
        close_app(cli, mon)


def open_ble_rpc(bench: Bench, timeout: float = 25.0):
    """Connect and pair over emulated BLE, then open an RPC session."""
    sock = bench.dir / "ble.sock"
    central = fe_ble.Central(sock, timeout=timeout)
    try:
        central.advertising(timeout)
        central.connect()
        central.mtu(517)
        mark = fe_ble.log_size(bench.uart)
        central.pair(pin=lambda: fe_ble.pin_from_log(bench.uart, mark, timeout=10.0))
        central.gatt()
        rpc = fe_ble.Rpc(central, timeout=timeout)
        return central, rpc
    except Exception:
        central.close()
        raise


def keeloq_pwm(key64: int, te: int = 400) -> list[int]:
    """Generate a 64-bit (+2 status bit) KeeLoq OOK pulse train in us."""
    out = []
    # Preamble (>= 3 short pulses) + short high + 10*te low header
    for _ in range(11):
        out.extend([te, -te])
    out.extend([te, -10 * te])
    # 64 payload bits (MSB first): 1 -> short high, long low; 0 -> long high, short low
    for bit in range(63, -1, -1):
        if (key64 >> bit) & 1:
            out.extend([te, -2 * te])
        else:
            out.extend([2 * te, -te])
    # 2 status bits + end-TX long low pause (>= 2*te + delta)
    out.extend([te, -te, te, -te, te, -40 * te])
    return out


def start_screen_stream(central: fe_ble.Central, rpc: fe_ble.Rpc) -> int:
    """Start RPC GUI screen stream and verify frames arrive."""
    answers = rpc.request(PB_GUI_START_SCREEN_STREAM)
    status = answers[-1].get(2, 0)
    if status != 0:
        raise RuntimeError(f"gui_start_screen_stream failed with status={status}")
    frames = drain_ble_frames(central, rpc, 0.8)
    return frames


def stop_screen_stream(rpc: fe_ble.Rpc) -> None:
    """Stop RPC GUI screen stream cleanly."""
    rpc.request(PB_GUI_STOP_SCREEN_STREAM)


def inject_signals(mon: Monitor, central, rpc, count: int) -> int:
    """Inject >= count varied Sub-GHz signals (including KeeLoq) over virtual air."""
    generators = [
        lambda i: fe_subghz.encode("princeton", (0x950000 + i) & 0xFFFFFF)[2],
        lambda i: fe_subghz.encode("came", (0xA00 + i) & 0xFFF, bits=12)[2],
        lambda i: fe_subghz.encode("came", (0xABCD00 + i) & 0xFFFFFF, bits=24)[2],
        lambda i: fe_subghz.encode("nice-flo", (0x500 + i) & 0xFFF, bits=12)[2],
        lambda i: fe_subghz.encode("gatetx", (0xC0FF00 + i) & 0xFFFFFF)[2],
        lambda i: fe_subghz.encode("linear", (0x200 + i) & 0x3FF)[2],
        lambda i: keeloq_pwm(0x123456789ABC0000 + i),
    ]
    sent = 0
    for i in range(count):
        sig = generators[i % len(generators)](i)
        mon.cmd("qom-set /machine/subghz rx @433920000," + ",".join(map(str, sig)))
        sent += 1
        if central is not None and rpc is not None:
            drain_ble_frames(central, rpc, 0.12)
        else:
            time.sleep(0.12)
    return sent


def resolve_firmware_arg(path_str: str) -> str:
    """Resolve an update directory to its sibling update .tgz if needed."""
    p = pathlib.Path(path_str).resolve()
    if p.is_dir():
        parent_tgz = sorted(p.parent.glob("flipper-z-f7-update-*.tgz"))
        if parent_tgz:
            return str(parent_tgz[0])
    return str(p)


def main() -> int:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(line_buffering=True)
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument(
        "firmware", help="Firmware update .tgz (or update directory with sibling .tgz)"
    )
    ap.add_argument(
        "--timeout", type=float, default=120.0, help="Boot timeout in seconds"
    )
    ap.add_argument(
        "--signals", type=int, default=56, help="Number of Sub-GHz signals to inject"
    )
    ap.add_argument(
        "--min-read-rpc-free",
        type=int,
        default=10240,
        help="Minimum required Free heap size (bytes) in Sub-GHz Read with RPC stream",
    )
    ap.add_argument(
        "--measure-only",
        action="store_true",
        help="Record measurements without failing on headroom threshold",
    )
    ap.add_argument("--json-out", help="Write JSON report to this path")
    ap.add_argument(
        "--keep", action="store_true", help="Keep throwaway FlipperEmu device directory"
    )
    args = ap.parse_args()

    firmware = resolve_firmware_arg(args.firmware)
    check_limit.arm(900)
    bench = Bench(f"ramcheck-{int(time.time())}-{os.getpid()}", firmware, args.timeout)
    results = {}
    checks = []

    def record(name: str, metrics: dict) -> None:
        results[name] = {
            "free_heap": metrics["free_heap"],
            "max_block": metrics["max_block"],
            "total_heap": metrics["total_heap"],
        }
        if metrics["free_heap"] is None or metrics["max_block"] is None:
            print(f"  [RAM] {name:28s} PARSE_FAILED raw={metrics['raw']!r}", flush=True)
            return
        print(
            f"  [RAM] {name:28s} free={metrics['free_heap']:6d} B  "
            f"max_block={metrics['max_block']:6d} B  total={metrics['total_heap']:6d} B",
            flush=True,
        )

    def add_check(label: str, ok: bool, detail: str = "") -> bool:
        checks.append((label, bool(ok), detail))
        print(
            f"  {'PASS' if ok else 'FAIL'}  {label}"
            + (f" ({detail})" if detail else ""),
            flush=True,
        )
        return ok

    mon = None
    cli = None
    try:
        boot_ok = bench.start(first=True)
        if not add_check("boot: Startup complete", boot_ok):
            return 1
        code, wait_out = bench.fe("wait", "--timeout", args.timeout)
        if not add_check("boot: storage & launcher ready", code == 0, wait_out.strip()):
            return 1

        mon = Monitor(str(bench.dir / "monitor.sock"))
        cli = FlipperCli(usb_endpoint(mon))
        cli.read_until_prompt(15)

        # Dismiss first-run welcome / desktop overlay if present.
        mon.press("back")
        time.sleep(1.0)

        # 1. Idle (BT off, no RPC)
        record("idle", measure_free(cli, 1.0))

        # 2. Sub-GHz menu & Sub-GHz Read (no RPC)
        open_out = cli.run('loader open "Sub-GHz"', timeout=20)
        add_check(
            "app: open Sub-GHz", wait_for_app_running(cli, "Sub-GHz"), open_out.strip()
        )
        record("subghz_menu", measure_free(cli, 1.0))

        mon.press("ok")
        time.sleep(1.2)
        record("subghz_read", measure_free(cli, 0.8))
        close_app(cli, mon)

        # 3. NFC
        nfc_out = cli.run('loader open "NFC"', timeout=20)
        if add_check(
            "app: open NFC", wait_for_app_running(cli, "NFC"), nfc_out.strip()
        ):
            record("nfc_menu", measure_free(cli, 1.0))
            mon.press("ok")
            time.sleep(1.0)
            record("nfc_read", measure_free(cli, 0.8))
            close_app(cli, mon)

        # 4. Bad KB
        badkb_out = cli.run('loader open "Bad KB"', timeout=20)
        if add_check(
            "app: open Bad KB", wait_for_app_running(cli, "Bad"), badkb_out.strip()
        ):
            record("badkb", measure_free(cli, 1.0))
            close_app(cli, mon)

        # 5. External SD .fap app
        sd_fap = find_sd_fap(cli)
        if sd_fap:
            fap_out = cli.run(f'loader open "{sd_fap}"', timeout=20)
            fap_name = pathlib.Path(sd_fap).stem
            if add_check(
                f"app: open SD .fap ({fap_name})",
                wait_for_app_running(cli, ""),
                f"{sd_fap}: {fap_out.strip()}",
            ):
                record("sd_fap", measure_free(cli, 1.0))
                close_app(cli, mon)
        else:
            add_check("app: find SD .fap", False, "no .fap found under /ext/apps")

        # 6. Enable Bluetooth + open single BLE RPC session for screen stream checks
        enable_bluetooth(cli, mon)
        record("idle_bt", measure_free(cli, 0.8))

        central, rpc = open_ble_rpc(bench, timeout=30.0)
        try:
            # Clear any pairing toast on desktop
            mon.press("back")
            time.sleep(0.5)

            # 6a. Idle + RPC screen stream
            idle_frames = start_screen_stream(central, rpc)
            add_check(
                "rpc: idle screen stream active",
                idle_frames > 0,
                f"frames={idle_frames}",
            )
            record("idle_rpc_stream", measure_free(cli, 0.8))
            stop_screen_stream(rpc)
            drain_ble_frames(central, rpc, 0.3)

            # 6b. Sub-GHz Read + RPC screen stream + 50+ Sub-GHz RX signals
            open_out2 = cli.run('loader open "Sub-GHz"', timeout=20)
            add_check(
                "app: open Sub-GHz (with RPC)",
                wait_for_app_running(cli, "Sub-GHz"),
                open_out2.strip(),
            )
            time.sleep(1.0)
            mon.press("ok")
            time.sleep(1.2)

            read_frames = start_screen_stream(central, rpc)
            add_check(
                "rpc: subghz read screen stream active",
                read_frames > 0,
                f"frames={read_frames}",
            )
            read_rpc = measure_free(cli, 0.8)
            record("subghz_read_rpc_stream", read_rpc)
            if not args.measure_only:
                add_check(
                    f"ram: subghz_read_rpc_stream >= {args.min_read_rpc_free} B",
                    (read_rpc["free_heap"] or 0) >= args.min_read_rpc_free,
                    f"free={read_rpc['free_heap']} B",
                )

            sent = inject_signals(mon, central, rpc, args.signals)
            after_rx = measure_free(cli, 1.0)
            record(f"subghz_read_rpc_after_{sent}_rx", after_rx)
            add_check(
                f"subghz: survived {sent} RX signals (incl. KeeLoq) with RPC active",
                sent >= args.signals and (after_rx["free_heap"] or 0) >= 2048,
                f"free={after_rx['free_heap']} B, max_block={after_rx['max_block']} B",
            )
            stop_screen_stream(rpc)
            drain_ble_frames(central, rpc, 0.3)
        finally:
            central.close()

        close_app(cli, mon)

        # 7. Verify 0 crashes and exactly 1 boot in UART log
        uart_text = bench.uart_text(every=True)
        boots = len(re.findall(r"Startup complete", uart_text))
        crashed = bool(CRASH.search(uart_text))
        add_check("stability: 0 crashes in UART log", not crashed)
        add_check(
            "stability: single boot (0 OOM reboots)", boots == 1, f"boots={boots}"
        )

    finally:
        try:
            uart_text = bench.uart_text(every=True)
            for line in uart_text.splitlines():
                if any(
                    k in line
                    for k in (
                        "SubGhzPlugins",
                        "Low memory",
                        "Not enough memory",
                        "CRASH",
                        "HardFault",
                        "furi_check",
                        "Keystore",
                        "Out of memory",
                    )
                ):
                    print(f"  [UART] {line}", flush=True)
        except Exception:
            pass
        if cli is not None:
            cli.close()
        if mon is not None:
            try:
                mon.cmd("quit")
            except Exception:
                pass
            mon.close()
        bench.stop()
        if not args.keep:
            shutil.rmtree(bench.dir, ignore_errors=True)

    payload = {
        "firmware": firmware,
        "measurements": results,
        "checks": [{"label": lbl, "ok": ok, "detail": det} for lbl, ok, det in checks],
    }
    if args.json_out:
        pathlib.Path(args.json_out).write_text(json.dumps(payload, indent=2) + "\n")

    failed = [c for c in checks if not c[1]]
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
