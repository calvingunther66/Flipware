"""Host tests for scripts/audit_slot_imports.py and the module-slot ABI."""

import importlib.util
import pathlib
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent.parent.parent

spec = importlib.util.spec_from_file_location(
    "audit_slot_imports", ROOT / "scripts" / "audit_slot_imports.py"
)
audit = importlib.util.module_from_spec(spec)
spec.loader.exec_module(audit)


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
        report = audit.audit_repo(
            ROOT, ROOT / "targets" / "f7" / "api_symbols.csv"
        )
        multi_paths = {a["path"]: set(a["groups"]) for a in report["multi_library_apps"]}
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


if __name__ == "__main__":
    unittest.main(verbosity=2)
