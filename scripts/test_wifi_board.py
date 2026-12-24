"""Unit tests for scripts/wifi_board.py."""

import importlib
import io
import json
import sys
import tarfile
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock

SCRIPTS_DIR = str(Path(__file__).resolve().parent)
if SCRIPTS_DIR not in sys.path:
    sys.path.insert(0, SCRIPTS_DIR)


def _import_wifi_board():
    fake_requests = types.ModuleType("requests")
    fake_serial = types.ModuleType("serial")
    fake_serial_tools = types.ModuleType("serial.tools")
    fake_list_ports = types.ModuleType("serial.tools.list_ports")
    fake_list_ports_common = types.ModuleType("serial.tools.list_ports_common")
    fake_list_ports_common.ListPortInfo = object
    fake_serial_tools.list_ports = fake_list_ports
    fake_serial.tools = fake_serial_tools

    fake_flipper_app = types.ModuleType("flipper.app")

    class _DummyApp:
        pass

    fake_flipper_app.App = _DummyApp

    stubs = {
        "requests": fake_requests,
        "serial": fake_serial,
        "serial.tools": fake_serial_tools,
        "serial.tools.list_ports": fake_list_ports,
        "serial.tools.list_ports_common": fake_list_ports_common,
        "flipper.app": fake_flipper_app,
    }
    sys.modules.pop("wifi_board", None)
    with mock.patch.dict(sys.modules, stubs):
        return importlib.import_module("wifi_board")


def _make_tgz_bytes() -> bytes:
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:gz") as tar:
        payload = b"esptool.py --port (PORT)\n"
        info = tarfile.TarInfo("flash.command")
        info.size = len(payload)
        tar.addfile(info, io.BytesIO(payload))
    return buf.getvalue()


def _make_index_response() -> mock.MagicMock:
    index = {
        "channels": [
            {
                "id": "release",
                "versions": [
                    {
                        "version": "1.0.0",
                        "changelog": "Initial release",
                        "files": [
                            {
                                "type": "full_tgz",
                                "url": "https://example.invalid/fw.tgz",
                            }
                        ],
                    }
                ],
            }
        ]
    }
    resp = mock.MagicMock()
    resp.status_code = 200
    resp.content = json.dumps(index).encode("utf-8")
    return resp


def _make_archive_response(data: bytes) -> mock.MagicMock:
    resp = mock.MagicMock()
    resp.status_code = 200
    resp.content = data
    return resp


class WifiBoardExtractFilterTest(unittest.TestCase):
    def test_extractall_uses_data_filter_when_available(self):
        wifi_board = _import_wifi_board()
        tgz_bytes = _make_tgz_bytes()
        downloader = wifi_board.UpdateDownloader()

        with tempfile.TemporaryDirectory() as tmpdir:
            fake_tar = mock.MagicMock()
            fake_cm = mock.MagicMock()
            fake_cm.__enter__.return_value = fake_tar
            fake_cm.__exit__.return_value = False

            fake_tarfile = mock.MagicMock()
            fake_tarfile.data_filter = object()
            fake_tarfile.open.return_value = fake_cm

            with (
                mock.patch.object(
                    wifi_board,
                    "requests",
                    mock.MagicMock(
                        get=mock.MagicMock(
                            side_effect=[
                                _make_index_response(),
                                _make_archive_response(tgz_bytes),
                            ]
                        )
                    ),
                ),
                mock.patch.object(wifi_board, "tarfile", fake_tarfile),
            ):
                ok = downloader.download("release", tmpdir)

            self.assertTrue(ok)
            fake_tar.extractall.assert_called_once_with(tmpdir, filter="data")

    def test_extractall_falls_back_without_data_filter(self):
        wifi_board = _import_wifi_board()
        tgz_bytes = _make_tgz_bytes()
        downloader = wifi_board.UpdateDownloader()

        with tempfile.TemporaryDirectory() as tmpdir:
            fake_tar = mock.MagicMock()
            fake_cm = mock.MagicMock()
            fake_cm.__enter__.return_value = fake_tar
            fake_cm.__exit__.return_value = False

            fake_tarfile = types.SimpleNamespace(
                open=mock.MagicMock(return_value=fake_cm)
            )

            with (
                mock.patch.object(
                    wifi_board,
                    "requests",
                    mock.MagicMock(
                        get=mock.MagicMock(
                            side_effect=[
                                _make_index_response(),
                                _make_archive_response(tgz_bytes),
                            ]
                        )
                    ),
                ),
                mock.patch.object(wifi_board, "tarfile", fake_tarfile),
            ):
                ok = downloader.download("release", tmpdir)

            self.assertTrue(ok)
            fake_tar.extractall.assert_called_once_with(tmpdir)


if __name__ == "__main__":
    unittest.main()
