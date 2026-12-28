"""Host tests for audit_slot_imports.py, build_slot.py and the module-slot ABI."""

import contextlib
import importlib.util
import io
import pathlib
import re
import struct
import sys
import tempfile
import types
import unittest
from unittest import mock

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent.parent.parent

spec = importlib.util.spec_from_file_location(
    "audit_slot_imports", ROOT / "scripts" / "audit_slot_imports.py"
)
audit = importlib.util.module_from_spec(spec)
spec.loader.exec_module(audit)

sys.path.insert(0, str(ROOT / "scripts"))
import build_slot  # noqa: E402


class ApiSymbolMappingTests(unittest.TestCase):
    def test_f7_api_symbols_map_cleanly_without_generics(self):
        sym_map = audit.load_api_symbol_groups(
            ROOT, ROOT / "targets" / "f7" / "api_symbols.csv"
        )
        self.assertIn("lfrfid_worker_alloc", sym_map)
        self.assertEqual(sym_map["lfrfid_worker_alloc"], {"lfrfid"})
        self.assertIn("lfrfid_protocols", sym_map)
        self.assertEqual(sym_map["lfrfid_protocols"], {"lfrfid"})
        self.assertIn("nfc_alloc", sym_map)
        self.assertEqual(sym_map["nfc_alloc"], {"nfc"})
        self.assertIn("crypto1_bit", sym_map)
        self.assertEqual(sym_map["crypto1_bit"], {"nfc"})
        self.assertIn("subghz_devices_begin", sym_map)
        self.assertEqual(sym_map["subghz_devices_begin"], {"subghz"})

        for generic in ("free", "malloc", "calloc", "realloc", "random"):
            self.assertNotIn(generic, sym_map)

    def test_live_main_and_system_apps(self):
        report = audit.audit_repo(
            ROOT,
            ROOT / "targets" / "f7" / "api_symbols.csv",
            roots=("applications/main", "applications/system"),
        )
        self.assertGreaterEqual(report["total_apps"], 15)
        self.assertIn("applications/main/lfrfid", report["by_group"]["lfrfid"])
        self.assertIn("applications/main/nfc", report["by_group"]["nfc"])
        self.assertIn("applications/main/subghz", report["by_group"]["subghz"])
        self.assertEqual(report["multi_library_apps"], [])

    def test_live_external_apps_when_checked_out(self):
        ext_dir = ROOT / "applications" / "external"
        if not any(ext_dir.glob("*/application.fam")):
            self.skipTest("applications/external submodule not checked out")
        report = audit.audit_repo(ROOT, ROOT / "targets" / "f7" / "api_symbols.csv")
        multi_paths = {
            a["path"]: set(a["groups"]) for a in report["multi_library_apps"]
        }
        self.assertEqual(
            multi_paths.get("applications/external/quac"),
            {"lfrfid", "nfc", "subghz"},
        )
        self.assertEqual(
            multi_paths.get("applications/external/esubghz_chat"),
            {"nfc", "subghz"},
        )
        self.assertEqual(
            multi_paths.get("applications/external/picopass"),
            {"lfrfid", "nfc"},
        )
        self.assertEqual(
            multi_paths.get("applications/external/seader"),
            {"lfrfid", "nfc"},
        )


class SlotLayoutTests(unittest.TestCase):
    """The slot addresses are written down in the HAL, the linker script and the build."""

    RADIO_STACK = 0x080D7000

    def setUp(self):
        text = (ROOT / "targets/f7/furi_hal/furi_hal_flash_i.h").read_text()
        self.hal = {
            name: int(value, 16)
            for name, value in re.findall(
                r"#define FURI_HAL_FLASH_MODULE_SLOT_(\w+)\s+\((0x\w+)U\)", text
            )
        }

    def test_areas_are_pages_in_a_row_below_the_radio_stack(self):
        hal = self.hal
        self.assertEqual(
            hal["MAIN_START"] + hal["MAIN_SIZE"],
            hal["SMALL_START"],
        )
        self.assertEqual(hal["SMALL_START"] + hal["SMALL_SIZE"], hal["JOURNAL"])
        self.assertEqual(hal["JOURNAL"] + 4096, self.RADIO_STACK)
        self.assertTrue(all(value % 4096 == 0 for value in hal.values()))

    def test_firmware_linker_script(self):
        text = (ROOT / "targets/f7/stm32wb55xx_flash.ld").read_text()
        symbols = dict(re.findall(r"__module_slot_(\w+)__\s*= (0x\w+);", text))
        self.assertEqual(int(symbols["start"], 16), self.hal["MAIN_START"])
        self.assertEqual(int(symbols["small_start"], 16), self.hal["SMALL_START"])
        self.assertEqual(int(symbols["end"], 16), self.hal["JOURNAL"])

    def test_build(self):
        text = (ROOT / "firmware.scons").read_text()
        for slot, ram_offset in (("main", 0), ("small", 64)):
            values = dict(
                re.findall(
                    r'(SLOT_\w+)="(\w+)"',
                    re.search(rf"slot_{slot} = dict\((.*?)\)", text, re.DOTALL)[1],
                )
            )
            name = slot.upper()
            self.assertEqual(int(values["SLOT_ORIGIN"], 16), self.hal[f"{name}_START"])
            self.assertEqual(int(values["SLOT_LENGTH"], 16), self.hal[f"{name}_SIZE"])
            self.assertEqual(int(values["SLOT_RAM_OFFSET"]), ram_offset)

    def test_emulator_check(self):
        text = (ROOT / ".github/emulator/slots_check.py").read_text()
        found = dict(re.findall(r"^(\w+) = (0x\w+) - FLASH$", text, re.MULTILINE))
        self.assertEqual(int(found["MAIN_SLOT"], 16), self.hal["MAIN_START"])
        self.assertEqual(int(found["SMALL_SLOT"], 16), self.hal["SMALL_START"])
        self.assertEqual(int(found["JOURNAL"], 16), self.hal["JOURNAL"])

    def test_library_ids(self):
        text = (ROOT / "firmware.scons").read_text()
        modules = re.search(r"SLOT_MODULES=\{(.*?)\}", text, re.DOTALL)[1]
        header = (
            ROOT / "lib/flipper_application/module_slots/module_slot_i.h"
        ).read_text()
        ids = {
            name.lower(): number
            for name, number in re.findall(r"ModuleSlotId(\w+) = (\d+)", header)
        }
        for name, number in re.findall(r'"(\w+)": (\d+)', modules):
            self.assertEqual(ids[name], number)


class StampTests(unittest.TestCase):
    """The header that scripts/build_slot.py writes into an image."""

    def stamp(self, data_size):
        header = struct.pack(
            build_slot.HEADER_FMT,
            build_slot.MODULE_SLOT_MAGIC,
            build_slot.MODULE_SLOT_ABI_VERSION,
            1,
            0,
            0,
            b"\xff" * 8,
            0,
            1,
            *(0,) * 5,
        )
        symbols = {
            "__slot_length__": 4096,
            "__slot_origin__": 0x08000000,
            "__slot_ram__": 0x20000000,
            "__slot_data_offset__": 256 - 8,
            "__slot_data_size__": data_size,
            "__slot_bss_size__": 0,
        }
        with tempfile.TemporaryDirectory() as tmp:
            raw = pathlib.Path(tmp) / "raw"
            out = pathlib.Path(tmp) / "out"
            raw.write_bytes(header.ljust(256, b"\0"))
            args = types.SimpleNamespace(
                raw=raw, out=out, slot_elf=None, fw_elf=None, slot_id=1
            )
            with (
                mock.patch.object(
                    build_slot, "_parse_elf32", return_value=(symbols, None)
                ),
                mock.patch.object(build_slot, "compute_fw_build_id", return_value=7),
                contextlib.redirect_stdout(io.StringIO()),
            ):
                build_slot.cmd_stamp(args)
            return struct.unpack_from(build_slot.HEADER_FMT, out.read_bytes(), 0)

    def test_image_with_all_of_its_data(self):
        header = self.stamp(data_size=8)
        self.assertEqual(header[3], 256)
        self.assertEqual(header[-2], 8)

    def test_data_past_the_end_is_refused(self):
        with self.assertRaisesRegex(ValueError, "after the image"):
            self.stamp(data_size=12)


class SyntheticAppAuditTests(unittest.TestCase):
    def test_detects_single_and_multi_library_apps_and_ignores_comments(self):
        with tempfile.TemporaryDirectory() as tmp:
            troot = pathlib.Path(tmp)
            # Symlink real lib/ and targets/ into temp workspace
            (troot / "lib").symlink_to(ROOT / "lib")
            (troot / "targets").symlink_to(ROOT / "targets")

            app1 = troot / "applications" / "main" / "single_rfid"
            app1.mkdir(parents=True)
            (app1 / "application.fam").write_text('App(appid="single_rfid")\n')
            (app1 / "main.c").write_text(
                "// #include <nfc/nfc.h>\n"
                "/* subghz_devices_begin(NULL); */\n"
                "#include <lfrfid/lfrfid_worker.h>\n"
                "void f(void) { free(0); lfrfid_worker_stop(0); }\n"
            )

            app2 = troot / "applications" / "external" / "combo_app"
            app2.mkdir(parents=True)
            (app2 / "application.fam").write_text('App(appid="combo_app")\n')
            (app2 / "combo.c").write_text(
                "#include <lib/nfc/helpers/crypto1.h>\n"
                "extern void subghz_devices_deinit(void);\n"
                "void g(void) { crypto1_bit(0, 0, 0); subghz_devices_deinit(); }\n"
            )

            report = audit.audit_repo(
                troot,
                troot / "targets" / "f7" / "api_symbols.csv",
                roots=("applications/main", "applications/external"),
            )
            self.assertEqual(report["total_apps"], 2)
            self.assertEqual(
                report["by_group"]["lfrfid"], ["applications/main/single_rfid"]
            )
            self.assertEqual(
                [a["path"] for a in report["multi_library_apps"]],
                ["applications/external/combo_app"],
            )
            self.assertEqual(
                report["multi_library_apps"][0]["groups"], ["nfc", "subghz"]
            )


class SlotRegistryTests(unittest.TestCase):
    """slot_registry.c must list what lib/subghz and the plugin bundles have, in order"""

    SUBGHZ = ROOT / "applications/main/subghz"

    @staticmethod
    def protocols(text, start):
        return re.findall(r"&(\w+)", text[text.index(start) :])

    def test_slot_registry_has_every_protocol_once_and_in_order(self):
        table = (self.SUBGHZ / "helpers/subghz_plugins_table.c").read_text()
        table = table[table.index("subghz_plugin_bundles[]") :]
        bundles = re.findall(r'^    \{"(\w+)",', table, re.MULTILINE)
        plugins = {
            path.name.removesuffix("_plugin.c"): path
            for path in self.SUBGHZ.glob("plugins/*/*_plugin.c")
        }
        self.assertEqual(set(bundles), set(plugins))

        items = "subghz_protocol_registry_items[]"
        library = ROOT / "lib/subghz/protocols/protocol_items.c"
        expected = self.protocols(library.read_text(), items)
        for bundle in bundles:
            expected += self.protocols(
                plugins[bundle].read_text(), "SUBGHZ_PROTOCOL_PLUGIN_DEFINE("
            )
        self.assertEqual(len(expected), len(set(expected)))
        registry = (self.SUBGHZ / "plugins/slot_registry.c").read_text()
        self.assertEqual(self.protocols(registry, items), expected)


if __name__ == "__main__":
    unittest.main(verbosity=2)
