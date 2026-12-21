import os
import sys
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "scripts"))

from fbt.appmanifest import AppManager


class TestAppManifestDeploy(unittest.TestCase):
    def test_u2f_manifest_relabel_and_deployable(self):
        mgr = AppManager()
        manifest_path = os.path.join(
            ROOT, "applications", "main", "u2f", "application.fam"
        )
        mgr.load_manifest(manifest_path, os.path.dirname(manifest_path))

        app = mgr.get("u2f")
        self.assertEqual(app.appid, "u2f")
        self.assertEqual(app.name, "U2F / Passkeys")
        self.assertEqual(app.fap_category, "USB")
        self.assertEqual(app.fap_description, "FIDO2 CTAP2.1 passkeys and U2F over USB")
        self.assertTrue(app.is_default_deployable)

    def test_zerofido_manifest_remains_bundled(self):
        mgr = AppManager()
        manifest_path = os.path.join(
            ROOT, "applications", "system", "zerofido", "application.fam"
        )
        mgr.load_manifest(manifest_path, os.path.dirname(manifest_path))

        app = mgr.get("zerofido")
        self.assertEqual(app.appid, "zerofido")
        self.assertEqual(app.fap_category, "USB")
        self.assertTrue(app.is_default_deployable)


if __name__ == "__main__":
    unittest.main()
