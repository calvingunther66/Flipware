#!/usr/bin/env python3
"""Tests for scripts/check_api_docs.py."""

import importlib.util
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
SPEC = importlib.util.spec_from_file_location(
    "check_api_docs", ROOT / "scripts" / "check_api_docs.py"
)
check_api_docs = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(check_api_docs)


class TestCheckApiDocs(unittest.TestCase):
    def test_repo_docs_match_current_api(self):
        api_csv = ROOT / "targets" / "f7" / "api_symbols.csv"
        docs = [ROOT / p for p in check_api_docs.DEFAULT_DOCS]
        errors = check_api_docs.check_docs(api_csv, docs)
        self.assertEqual(errors, [])

    def test_detects_api_bump_without_doc_update(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            csv_file = tmp_path / "api_symbols.csv"
            csv_file.write_text(
                "entry,status,name,type,params\nVersion,+,89.0,,\n", encoding="utf-8"
            )
            install_md = tmp_path / "Install.md"
            install_md.write_text("Flipware uses API 88.3.\n", encoding="utf-8")
            faq_html = tmp_path / "faq.html"
            faq_html.write_text("<p>Flipware uses API 88.3.</p>\n", encoding="utf-8")

            errors = check_api_docs.check_docs(csv_file, [install_md, faq_html])
            self.assertEqual(len(errors), 2)
            self.assertTrue(any("API 89.0" in e for e in errors))

    def test_detects_stale_momentum_claim(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            csv_file = tmp_path / "api_symbols.csv"
            csv_file.write_text(
                "entry,status,name,type,params\nVersion,+,88.3,,\n", encoding="utf-8"
            )
            doc = tmp_path / "ReadMe.md"
            doc.write_text(
                "Flipware uses API 88.3. Apps built for Momentum keep working.\n",
                encoding="utf-8",
            )

            errors = check_api_docs.check_docs(csv_file, [doc])
            self.assertEqual(len(errors), 1)
            self.assertIn("stale compatibility statement", errors[0])


if __name__ == "__main__":
    unittest.main()
