import logging
import os
import subprocess
import sys
import tempfile
import types
import unittest
from unittest import mock

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "scripts"))

# host-tests CI runs in a minimal venv without colorlog or pyelftools.
try:
    import colorlog  # noqa: F401
except ImportError:
    colorlog_stub = types.ModuleType("colorlog")
    colorlog_stub.getLogger = logging.getLogger
    colorlog_stub.StreamHandler = logging.StreamHandler
    colorlog_stub.ColoredFormatter = lambda fmt, **kw: logging.Formatter(
        fmt.replace("%(log_color)s", "")
    )
    sys.modules["colorlog"] = colorlog_stub

try:
    import elftools.elf.elffile  # noqa: F401
except ImportError:

    class _StubRelocationSection:
        pass

    class _StubSymbolTableSection:
        pass

    class _StubELFFile:
        def __init__(self, stream):
            self.stream = stream

    sys.modules["elftools"] = types.ModuleType("elftools")
    sys.modules["elftools.elf"] = types.ModuleType("elftools.elf")

    elffile_mod = types.ModuleType("elftools.elf.elffile")
    elffile_mod.ELFFile = _StubELFFile
    sys.modules["elftools.elf.elffile"] = elffile_mod

    reloc_mod = types.ModuleType("elftools.elf.relocation")
    reloc_mod.RelocationSection = _StubRelocationSection
    sys.modules["elftools.elf.relocation"] = reloc_mod

    sections_mod = types.ModuleType("elftools.elf.sections")
    sections_mod.SymbolTableSection = _StubSymbolTableSection
    sys.modules["elftools.elf.sections"] = sections_mod

import fastfap


class FakeSymbol:
    def __init__(self, name, st_shndx, st_value):
        self.name = name
        self._fields = {"st_shndx": st_shndx, "st_value": st_value}

    def __getitem__(self, key):
        return self._fields[key]


class FakeRelocation:
    def __init__(self, sym_id, offset, rel_type):
        self.entry = {
            "r_info_sym": sym_id,
            "r_offset": offset,
            "r_info_type": rel_type,
        }


class FakeSymbolTableSection(fastfap.SymbolTableSection):
    def __init__(self, symbols):
        self._symbols = symbols

    def get_symbol(self, symbol_id):
        return self._symbols[symbol_id]


class FakeRelocationSection(fastfap.RelocationSection):
    def __init__(self, name, relocations):
        self.name = name
        self._relocations = relocations

    def iter_relocations(self):
        return iter(self._relocations)


class FakeELFFile:
    def __init__(self, sections):
        self._sections = sections

    def iter_sections(self):
        return iter(self._sections)


class TestFastFap(unittest.TestCase):
    def _make_dummy_fap(self, directory, name="app.fap"):
        path = os.path.join(directory, name)
        with open(path, "wb") as f:
            f.write(b"\x7fELF")
        return path

    def test_batches_multiple_sections_into_single_objcopy_call(self):
        symtab = FakeSymbolTableSection(
            {
                1: FakeSymbol("furi_log_print", "SHN_UNDEF", 0),
                2: FakeSymbol("local_fn", 3, 0x20),
            }
        )
        rel_text = FakeRelocationSection(
            ".rel.text",
            [
                FakeRelocation(1, 0x10, 2),
                FakeRelocation(1, 0x24, 2),
                FakeRelocation(2, 0x38, 1),
            ],
        )
        rel_rodata = FakeRelocationSection(
            ".rel.rodata",
            [
                FakeRelocation(2, 0x04, 2),
            ],
        )
        fake_elf = FakeELFFile([symtab, rel_text, rel_rodata])

        captured = {}

        def fake_run(cmd, check=False, env=None):
            captured["cmd"] = list(cmd)
            captured["check"] = check
            captured["env"] = env
            payloads = {}
            i = 1
            while i < len(cmd) - 1:
                self.assertEqual(cmd[i], "--add-section")
                sec_name, filepath = cmd[i + 1].split("=", 1)
                self.assertTrue(os.path.isfile(filepath))
                with open(filepath, "rb") as f:
                    payloads[sec_name] = f.read()
                i += 2
            captured["payloads"] = payloads
            return subprocess.CompletedProcess(cmd, 0)

        custom_env = {"PATH": "/custom/toolchain/bin"}
        with tempfile.TemporaryDirectory() as tmp:
            fap_path = self._make_dummy_fap(tmp)
            with (
                mock.patch.object(fastfap, "ELFFile", return_value=fake_elf),
                mock.patch.object(
                    fastfap.subprocess, "run", side_effect=fake_run
                ) as run_mock,
            ):
                rc = fastfap.process_fap(
                    fap_path,
                    "/custom/toolchain/bin/arm-none-eabi-objcopy",
                    logger=logging.getLogger("test_fastfap"),
                    env=custom_env,
                )

        self.assertEqual(rc, 0)
        self.assertEqual(run_mock.call_count, 1)
        self.assertTrue(captured["check"])
        self.assertEqual(captured["env"], custom_env)
        self.assertEqual(
            captured["cmd"][0], "/custom/toolchain/bin/arm-none-eabi-objcopy"
        )
        self.assertEqual(captured["cmd"][-1], fap_path)
        self.assertEqual(
            list(captured["payloads"].keys()),
            [".fast.rel.text", ".fast.rel.rodata"],
        )

        expected_text = fastfap.serialize_relsection_data(
            {
                fastfap.UniqueRelData(0, 0, 2, "furi_log_print"): [0x10, 0x24],
                fastfap.UniqueRelData(3, 0x20, 1, "local_fn"): [0x38],
            }
        )
        expected_rodata = fastfap.serialize_relsection_data(
            {
                fastfap.UniqueRelData(3, 0x20, 2, "local_fn"): [0x04],
            }
        )
        self.assertEqual(captured["payloads"][".fast.rel.text"], expected_text)
        self.assertEqual(captured["payloads"][".fast.rel.rodata"], expected_rodata)

    def test_empty_relocations_is_noop(self):
        symtab = FakeSymbolTableSection({})
        fake_elf = FakeELFFile([symtab])

        with tempfile.TemporaryDirectory() as tmp:
            fap_path = self._make_dummy_fap(tmp)
            with (
                mock.patch.object(fastfap, "ELFFile", return_value=fake_elf),
                mock.patch.object(fastfap.subprocess, "run") as run_mock,
            ):
                rc = fastfap.process_fap(
                    fap_path,
                    "arm-none-eabi-objcopy",
                    logger=logging.getLogger("test_fastfap"),
                )

        self.assertEqual(rc, 0)
        run_mock.assert_not_called()

    def test_missing_symbol_table_returns_error(self):
        rel_text = FakeRelocationSection(".rel.text", [])
        fake_elf = FakeELFFile([rel_text])

        with tempfile.TemporaryDirectory() as tmp:
            fap_path = self._make_dummy_fap(tmp)
            with (
                mock.patch.object(fastfap, "ELFFile", return_value=fake_elf),
                mock.patch.object(fastfap.subprocess, "run") as run_mock,
            ):
                rc = fastfap.process_fap(
                    fap_path,
                    "arm-none-eabi-objcopy",
                    logger=logging.getLogger("test_fastfap"),
                )

        self.assertEqual(rc, 1)
        run_mock.assert_not_called()

    def test_unknown_relocation_section_name_returns_error(self):
        symtab = FakeSymbolTableSection({})
        bad_rel = FakeRelocationSection(".weird.text", [])
        fake_elf = FakeELFFile([symtab, bad_rel])

        with tempfile.TemporaryDirectory() as tmp:
            fap_path = self._make_dummy_fap(tmp)
            with (
                mock.patch.object(fastfap, "ELFFile", return_value=fake_elf),
                mock.patch.object(fastfap.subprocess, "run") as run_mock,
            ):
                rc = fastfap.process_fap(
                    fap_path,
                    "arm-none-eabi-objcopy",
                    logger=logging.getLogger("test_fastfap"),
                )

        self.assertEqual(rc, 1)
        run_mock.assert_not_called()

    def test_duplicate_temp_file_returns_error_without_running_objcopy(self):
        symtab = FakeSymbolTableSection({1: FakeSymbol("sym", 1, 0)})
        rel1 = FakeRelocationSection(".rel.text", [FakeRelocation(1, 0x0, 2)])
        rel2 = FakeRelocationSection(".rel.text", [FakeRelocation(1, 0x4, 2)])
        fake_elf = FakeELFFile([symtab, rel1, rel2])

        with tempfile.TemporaryDirectory() as tmp:
            fap_path = self._make_dummy_fap(tmp)
            with (
                mock.patch.object(fastfap, "ELFFile", return_value=fake_elf),
                mock.patch.object(fastfap.subprocess, "run") as run_mock,
            ):
                rc = fastfap.process_fap(
                    fap_path,
                    "arm-none-eabi-objcopy",
                    logger=logging.getLogger("test_fastfap"),
                )

        self.assertEqual(rc, 1)
        run_mock.assert_not_called()

    def test_objcopy_nonzero_returncode_returns_error(self):
        symtab = FakeSymbolTableSection({1: FakeSymbol("sym", 1, 0)})
        rel = FakeRelocationSection(".rel.text", [FakeRelocation(1, 0x0, 2)])
        fake_elf = FakeELFFile([symtab, rel])

        with tempfile.TemporaryDirectory() as tmp:
            fap_path = self._make_dummy_fap(tmp)
            with (
                mock.patch.object(fastfap, "ELFFile", return_value=fake_elf),
                mock.patch.object(
                    fastfap.subprocess,
                    "run",
                    return_value=subprocess.CompletedProcess([], 2),
                ),
            ):
                rc = fastfap.process_fap(
                    fap_path,
                    "arm-none-eabi-objcopy",
                    logger=logging.getLogger("test_fastfap"),
                )

        self.assertEqual(rc, 1)

    def test_cli_main_entry_compatibility(self):
        with tempfile.TemporaryDirectory() as tmp:
            fap_path = self._make_dummy_fap(tmp)
            with mock.patch.object(fastfap, "process_fap", return_value=0) as proc_mock:
                app = fastfap.Main(no_exit=True)
                rc = app([fap_path, "/usr/bin/arm-none-eabi-objcopy"])

        self.assertEqual(rc, 0)
        proc_mock.assert_called_once_with(
            fap_path,
            "/usr/bin/arm-none-eabi-objcopy",
            logger=app.logger,
        )


if __name__ == "__main__":
    unittest.main()
