"""Unit tests for scripts/User/FlipperPlaylist.py."""

import builtins
import importlib.util
import subprocess
import sys
import types
import unittest
from pathlib import Path
from unittest import mock

PLAYLIST_PATH = Path(__file__).resolve().parent / "FlipperPlaylist.py"


def _load_playlist_module():
    spec = importlib.util.spec_from_file_location(
        "flipper_playlist_under_test", PLAYLIST_PATH
    )
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class FlipperPlaylistImportTest(unittest.TestCase):
    def test_existing_easygui_does_not_invoke_pip(self):
        fake_easygui = types.ModuleType("easygui")
        sentinel = object()
        fake_easygui.diropenbox = sentinel

        with (
            mock.patch.dict(sys.modules, {"easygui": fake_easygui}),
            mock.patch.object(subprocess, "check_call") as check_call,
        ):
            mod = _load_playlist_module()

        self.assertIs(mod.diropenbox, sentinel)
        check_call.assert_not_called()

    def test_missing_easygui_installs_via_python_m_pip(self):
        fake_easygui = types.ModuleType("easygui")
        sentinel = object()
        fake_easygui.diropenbox = sentinel

        real_import = builtins.__import__
        attempts = {"easygui": 0}

        def fake_import(name, globals=None, locals=None, fromlist=(), level=0):
            if name == "easygui":
                attempts["easygui"] += 1
                if attempts["easygui"] == 1:
                    raise ImportError("No module named 'easygui'")
                return fake_easygui
            return real_import(name, globals, locals, fromlist, level)

        with (
            mock.patch.dict(sys.modules),
            mock.patch.object(builtins, "__import__", side_effect=fake_import),
            mock.patch.object(subprocess, "check_call") as check_call,
        ):
            sys.modules.pop("easygui", None)
            mod = _load_playlist_module()

        check_call.assert_called_once_with(
            [sys.executable, "-m", "pip", "install", "easygui"]
        )
        self.assertIs(mod.diropenbox, sentinel)
        self.assertEqual(attempts["easygui"], 2)


if __name__ == "__main__":
    unittest.main()
