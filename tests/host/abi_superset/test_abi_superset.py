#!/usr/bin/env python3
"""Tests for targets/*/api_symbols.csv exports and scripts/check_abi_superset.py."""

import importlib.util
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
SPEC = importlib.util.spec_from_file_location(
    "check_abi_superset", ROOT / "scripts" / "check_abi_superset.py"
)
check_abi_superset = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(check_abi_superset)


CSV_HEADER = "entry,status,name,type,params\n"


def write_csv(path: Path, version: str, rows: list[str]) -> Path:
    content = CSV_HEADER + f"Version,+,{version},,\n" + "".join(f"{r}\n" for r in rows)
    path.write_text(content, encoding="utf-8")
    return path


class TestTargetApiSymbols(unittest.TestCase):
    def test_f7_exports_official_88_2_symbols(self):
        version, symbols = check_abi_superset.load_api_symbols(
            ROOT / "targets" / "f7" / "api_symbols.csv"
        )
        self.assertEqual(version, (88, 5))

        self.assertIn(
            ("Function", "subghz_protocol_decoder_bin_raw_free_buffers"), symbols
        )
        self.assertIn(("Function", "mf_classic_listener_set_prng_mode"), symbols)
        self.assertIn(("Function", "nfc_listener_get_protocol_listener"), symbols)

        self.assertIn(("Function", "mf_desfire_send_chunks"), symbols)
        desfire = symbols[("Function", "mf_desfire_send_chunks")]
        self.assertEqual(desfire.type, "MfDesfireError")
        self.assertEqual(
            desfire.params, "MfDesfirePoller*, const BitBuffer*, BitBuffer*"
        )

        self.assertIn(("Function", "view_dispatcher_check_id"), symbols)
        vd_check = symbols[("Function", "view_dispatcher_check_id")]
        self.assertEqual(vd_check.type, "_Bool")
        self.assertEqual(vd_check.params, "ViewDispatcher*, uint32_t")

        self.assertIn(("Function", "widget_add_text_box_element"), symbols)
        widget = symbols[("Function", "widget_add_text_box_element")]
        self.assertEqual(widget.type, "WidgetElement*")

    def test_f18_exports_view_dispatcher_check_id_and_matches_version(self):
        f7_ver, _ = check_abi_superset.load_api_symbols(
            ROOT / "targets" / "f7" / "api_symbols.csv"
        )
        f18_ver, f18_syms = check_abi_superset.load_api_symbols(
            ROOT / "targets" / "f18" / "api_symbols.csv"
        )
        self.assertEqual(f18_ver, f7_ver)
        self.assertIn(("Function", "view_dispatcher_check_id"), f18_syms)
        vd_check = f18_syms[("Function", "view_dispatcher_check_id")]
        self.assertEqual(vd_check.type, "_Bool")
        self.assertEqual(vd_check.params, "ViewDispatcher*, uint32_t")


class TestCheckAbiSuperset(unittest.TestCase):
    def test_superset_with_allowlisted_return_widening_passes(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            base = write_csv(
                tmp_path / "base.csv",
                "88.2",
                [
                    'Function,+,mf_desfire_send_chunks,MfDesfireError,"MfDesfirePoller*, const BitBuffer*, BitBuffer*"',
                    'Function,+,view_dispatcher_check_id,_Bool,"ViewDispatcher*, uint32_t"',
                    'Function,+,widget_add_text_box_element,void,"Widget*, uint8_t, uint8_t, uint8_t, uint8_t, Align, Align, const char*, _Bool"',
                    "Function,-,disabled_fn,void,",
                    "Variable,+,g_flag,uint32_t,",
                ],
            )
            cand = write_csv(
                tmp_path / "cand.csv",
                "88.3",
                [
                    'Function,+,mf_desfire_send_chunks,MfDesfireError,"MfDesfirePoller*, const BitBuffer*, BitBuffer*"',
                    'Function,+,view_dispatcher_check_id,_Bool,"ViewDispatcher*, uint32_t"',
                    'Function,+,widget_add_text_box_element,WidgetElement*,"Widget*, uint8_t, uint8_t, uint8_t, uint8_t, Align, Align, const char*, _Bool"',
                    "Function,+,extra_flipware_fn,void,",
                    "Variable,+,g_flag,uint32_t,",
                ],
            )

            skipped, errors, _ = check_abi_superset.check_abi_superset(base, cand)
            self.assertFalse(skipped)
            self.assertEqual(errors, [])

    def test_missing_or_disabled_symbol_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            base = write_csv(
                tmp_path / "base.csv",
                "88.2",
                [
                    'Function,+,mf_desfire_send_chunks,MfDesfireError,"MfDesfirePoller*, const BitBuffer*, BitBuffer*"',
                    'Function,+,view_dispatcher_check_id,_Bool,"ViewDispatcher*, uint32_t"',
                ],
            )
            cand = write_csv(
                tmp_path / "cand.csv",
                "88.3",
                [
                    'Function,-,view_dispatcher_check_id,_Bool,"ViewDispatcher*, uint32_t"',
                ],
            )

            skipped, errors, _ = check_abi_superset.check_abi_superset(base, cand)
            self.assertFalse(skipped)
            self.assertEqual(len(errors), 2)
            self.assertTrue(any("mf_desfire_send_chunks" in e for e in errors))
            self.assertTrue(any("view_dispatcher_check_id" in e for e in errors))

    def test_param_mismatch_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            base = write_csv(
                tmp_path / "base.csv",
                "88.2",
                [
                    'Function,+,view_dispatcher_check_id,_Bool,"ViewDispatcher*, uint32_t"'
                ],
            )
            cand = write_csv(
                tmp_path / "cand.csv",
                "88.3",
                [
                    'Function,+,view_dispatcher_check_id,_Bool,"ViewDispatcher*, int32_t"'
                ],
            )

            skipped, errors, _ = check_abi_superset.check_abi_superset(base, cand)
            self.assertFalse(skipped)
            self.assertEqual(len(errors), 1)
            self.assertIn("params mismatch", errors[0])

    def test_unallowlisted_return_widening_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            base = write_csv(
                tmp_path / "base.csv",
                "88.2",
                ["Function,+,some_void_fn,void,Widget*"],
            )
            cand = write_csv(
                tmp_path / "cand.csv",
                "88.3",
                ["Function,+,some_void_fn,WidgetElement*,Widget*"],
            )

            skipped, errors, _ = check_abi_superset.check_abi_superset(base, cand)
            self.assertFalse(skipped)
            self.assertEqual(len(errors), 1)
            self.assertIn("return type mismatch", errors[0])

    def test_variable_type_mismatch_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            base = write_csv(
                tmp_path / "base.csv",
                "88.2",
                ["Variable,+,g_var,uint32_t,"],
            )
            cand = write_csv(
                tmp_path / "cand.csv",
                "88.3",
                ["Variable,+,g_var,uint16_t,"],
            )

            skipped, errors, _ = check_abi_superset.check_abi_superset(base, cand)
            self.assertFalse(skipped)
            self.assertEqual(len(errors), 1)
            self.assertIn("type mismatch", errors[0])

    def test_different_major_version_is_skipped(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            base = write_csv(
                tmp_path / "base.csv",
                "89.0",
                ["Function,+,brand_new_89_fn,void,"],
            )
            cand = write_csv(tmp_path / "cand.csv", "88.3", [])

            skipped, errors, summary = check_abi_superset.check_abi_superset(base, cand)
            self.assertTrue(skipped)
            self.assertEqual(errors, [])
            self.assertIn("SKIP", summary)


if __name__ == "__main__":
    unittest.main()
