"""Unit tests for scripts/flipper/utils/cli.py."""

import logging
import sys
import types
import unittest
from pathlib import Path
from unittest import mock

SCRIPTS_DIR = str(Path(__file__).resolve().parents[1])
if SCRIPTS_DIR not in sys.path:
    sys.path.insert(0, SCRIPTS_DIR)

try:
    import serial  # noqa: F401
    import serial.tools.list_ports  # noqa: F401
except ModuleNotFoundError:
    serial_stub = types.ModuleType("serial")

    class _DummySerial:
        pass

    serial_stub.Serial = _DummySerial
    tools_stub = types.ModuleType("serial.tools")
    list_ports_stub = types.ModuleType("serial.tools.list_ports")
    list_ports_stub.grep = lambda pattern: []
    tools_stub.list_ports = list_ports_stub
    serial_stub.tools = tools_stub
    sys.modules["serial"] = serial_stub
    sys.modules["serial.tools"] = tools_stub
    sys.modules["serial.tools.list_ports"] = list_ports_stub

from flipper.utils import cli


class _FakeReader:
    def __init__(self, responses: list[bytes]):
        self._responses = list(responses)
        self.calls: list[str] = []

    def until(self, eol: str = "\n", cut_eol: bool = True) -> bytes:
        self.calls.append(eol)
        return self._responses.pop(0)


class _FakeStorage:
    CLI_EOL = "\r\n"

    def __init__(self, responses: list[bytes]):
        self.read = _FakeReader(responses)
        self.sent: list[str] = []

    def send_and_wait_eol(self, line: str) -> None:
        self.sent.append(line)


class ConnectFlipperTest(unittest.TestCase):
    def setUp(self):
        self.logger = logging.getLogger("test_cli.connect_flipper")
        self.logger.setLevel(logging.DEBUG)

    def test_retries_port_resolution_then_starts(self):
        mock_storage = mock.MagicMock()
        with (
            mock.patch.object(
                cli, "resolve_port", side_effect=[None, None, "/dev/ttyACM0"]
            ) as mock_resolve,
            mock.patch.object(
                cli, "FlipperStorage", return_value=mock_storage
            ) as mock_storage_cls,
            mock.patch.object(cli.time, "sleep") as mock_sleep,
        ):
            result = cli.connect_flipper(self.logger, "auto", retry_count=3)

        self.assertIs(result, mock_storage)
        self.assertEqual(mock_resolve.call_count, 3)
        mock_storage_cls.assert_called_once_with("/dev/ttyACM0")
        mock_storage.start.assert_called_once_with()
        self.assertEqual(mock_sleep.call_args_list, [mock.call(1)] * 3)

    def test_returns_none_when_port_not_found(self):
        with (
            mock.patch.object(cli, "resolve_port", return_value=None) as mock_resolve,
            mock.patch.object(cli, "FlipperStorage") as mock_storage_cls,
            mock.patch.object(cli.time, "sleep") as mock_sleep,
            self.assertLogs(self.logger, level="INFO") as logs,
        ):
            result = cli.connect_flipper(self.logger, "auto", retry_count=2)

        self.assertIsNone(result)
        self.assertEqual(mock_resolve.call_count, 2)
        mock_storage_cls.assert_not_called()
        self.assertEqual(mock_sleep.call_args_list, [mock.call(1)] * 2)
        self.assertTrue(any("Failed to find flipper" in msg for msg in logs.output))

    def test_retries_oserror_on_start_until_success(self):
        mock_storage = mock.MagicMock()
        mock_storage.start.side_effect = [OSError("busy"), OSError("timeout"), None]
        with (
            mock.patch.object(cli, "resolve_port", return_value="/dev/ttyACM0"),
            mock.patch.object(cli, "FlipperStorage", return_value=mock_storage),
            mock.patch.object(cli.time, "sleep") as mock_sleep,
        ):
            result = cli.connect_flipper(self.logger, "/dev/ttyACM0", retry_count=3)

        self.assertIs(result, mock_storage)
        self.assertEqual(mock_storage.start.call_count, 3)
        # 1 sleep for port resolution + 2 sleeps after failed starts
        self.assertEqual(mock_sleep.call_args_list, [mock.call(1)] * 3)

    def test_logs_error_and_returns_none_when_start_retries_exhausted(self):
        mock_storage = mock.MagicMock()
        mock_storage.start.side_effect = OSError("device disconnected")
        with (
            mock.patch.object(cli, "resolve_port", return_value="/dev/ttyACM0"),
            mock.patch.object(cli, "FlipperStorage", return_value=mock_storage),
            mock.patch.object(cli.time, "sleep") as mock_sleep,
            self.assertLogs(self.logger, level="ERROR") as logs,
        ):
            result = cli.connect_flipper(self.logger, "/dev/ttyACM0", retry_count=2)

        self.assertIsNone(result)
        self.assertEqual(mock_storage.start.call_count, 2)
        # 1 sleep for port resolution + 2 sleeps after failed starts
        self.assertEqual(mock_sleep.call_args_list, [mock.call(1)] * 3)
        self.assertTrue(
            any(
                "Flipper failed to start after all retries." in msg
                for msg in logs.output
            )
        )


class CloseRunningAppTest(unittest.TestCase):
    def setUp(self):
        self.logger = logging.getLogger("test_cli.close_running_app")
        self.logger.setLevel(logging.DEBUG)

    def test_returns_true_immediately_when_no_application_running(self):
        storage = _FakeStorage([b"No application is running", b""])
        with mock.patch.object(cli.time, "sleep") as mock_sleep:
            result = cli.close_running_app(storage, self.logger)

        self.assertTrue(result)
        self.assertEqual(storage.sent, ["loader close\r"])
        self.assertEqual(storage.read.calls, [storage.CLI_EOL, storage.CLI_EOL])
        mock_sleep.assert_not_called()

    def test_closes_app_and_waits_before_no_application(self):
        storage = _FakeStorage(
            [
                b"App was closed",
                b"",
                b"No application is running",
                b"",
            ]
        )
        with (
            mock.patch.object(cli.time, "sleep") as mock_sleep,
            self.assertLogs(self.logger, level="INFO") as logs,
        ):
            result = cli.close_running_app(
                storage, self.logger, max_attempts=10, post_close_delay=0.2
            )

        self.assertTrue(result)
        self.assertEqual(storage.sent, ["loader close\r", "loader close\r"])
        self.assertEqual(len(storage.read.calls), 4)
        mock_sleep.assert_called_once_with(0.2)
        self.assertTrue(any("App closed" in msg for msg in logs.output))

    def test_returns_false_on_unexpected_response(self):
        storage = _FakeStorage([b"Loader error: busy"])
        with (
            mock.patch.object(cli.time, "sleep") as mock_sleep,
            self.assertLogs(self.logger, level="ERROR") as logs,
        ):
            result = cli.close_running_app(storage, self.logger)

        self.assertFalse(result)
        self.assertEqual(storage.sent, ["loader close\r"])
        mock_sleep.assert_not_called()
        self.assertTrue(
            any("Unexpected response: Loader error: busy" in msg for msg in logs.output)
        )

    def test_returns_true_after_max_attempts_of_was_closed(self):
        storage = _FakeStorage([b"App was closed", b""] * 10)
        with mock.patch.object(cli.time, "sleep") as mock_sleep:
            result = cli.close_running_app(
                storage, self.logger, max_attempts=10, post_close_delay=0.2
            )

        self.assertTrue(result)
        self.assertEqual(storage.sent, ["loader close\r"] * 10)
        self.assertEqual(mock_sleep.call_args_list, [mock.call(0.2)] * 10)


if __name__ == "__main__":
    unittest.main()
