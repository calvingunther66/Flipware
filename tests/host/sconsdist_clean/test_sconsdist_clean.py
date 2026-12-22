#!/usr/bin/env python3
"""sconsdist.py must not delete what SCons installs into dist/ next to it.

`./fbt updater_package fap_dist` runs sconsdist.py and SCons Install() in parallel, both
in dist/f7-C. Wiping the whole folder made the build fail at random with
"debug_elf/<app>_d.elf: No such file or directory".
"""

import importlib
import logging
import os
import sys
import tempfile
import unittest
from argparse import Namespace
from unittest import mock

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "../../.."))
sys.path.insert(0, os.path.join(ROOT, "scripts"))

# Packages from the fbt toolchain that the cleanup does not use.
for name in ("ansi", "ansi.color", "colorlog", "heatshrink2"):
    try:
        importlib.import_module(name)
    except ImportError:
        sys.modules[name] = mock.MagicMock()

import sconsdist  # noqa: E402


def touch(path):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write("x")


class CleanTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.addCleanup(os.chdir, os.getcwd())
        os.chdir(self.tmp.name)
        self.main = sconsdist.Main.__new__(sconsdist.Main)
        self.main.logger = logging.getLogger("test")

    def run_copy(self, noclean=False):
        self.main.args = Namespace(
            project=["f7-firmware-C"], noclean=noclean, version="", suffix="test"
        )
        self.assertEqual(self.main.copy(), 0)

    def test_keeps_installed_apps_and_removes_the_rest(self):
        kept = [
            "dist/f7-C/apps/NFC/a.fap",
            "dist/f7-C/apps_data/nfc/plugins/b.fal",
            "dist/f7-C/debug_elf/a_d.elf",
        ]
        stale = [
            "dist/f7-C/flipper-z-f7-full-old.bin",
            "dist/f7-C/f7-update-old/update.fuf",
            "dist/f7-C/slots/old.bin",
        ]
        for path in kept + stale:
            touch(path)
        self.run_copy()
        for path in kept:
            self.assertTrue(os.path.exists(path), path)
        for path in stale:
            self.assertFalse(os.path.exists(path), path)
        self.assertFalse(os.path.exists("dist/f7-C/f7-update-old"))

    def test_noclean_keeps_everything(self):
        touch("dist/f7-C/old.bin")
        self.run_copy(noclean=True)
        self.assertTrue(os.path.exists("dist/f7-C/old.bin"))

    def test_creates_missing_output_dir(self):
        self.run_copy()
        self.assertTrue(os.path.isdir("dist/f7-C"))


if __name__ == "__main__":
    unittest.main()
