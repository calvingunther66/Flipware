import os
import sys
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "scripts"))

from fbt.appmanifest import AppManager, FlipperApplication, FlipperAppType


class TestAppManifestDeploy(unittest.TestCase):
    def test_fap_default_deploy_flag(self):
        default_app = FlipperApplication(
            appid="sample_ext",
            apptype=FlipperAppType.EXTERNAL,
            fap_category="USB",
        )
        self.assertTrue(default_app.fap_default_deploy)
        self.assertTrue(default_app.is_default_deployable)

        opt_out_app = FlipperApplication(
            appid="sample_opt_out",
            apptype=FlipperAppType.EXTERNAL,
            fap_category="USB",
            fap_default_deploy=False,
        )
        self.assertFalse(opt_out_app.fap_default_deploy)
        self.assertFalse(opt_out_app.is_default_deployable)

        debug_app = FlipperApplication(
            appid="sample_debug",
            apptype=FlipperAppType.DEBUG,
            fap_category="USB",
            fap_default_deploy=True,
        )
        self.assertFalse(debug_app.is_default_deployable)

        example_app = FlipperApplication(
            appid="sample_example",
            apptype=FlipperAppType.EXTERNAL,
            fap_category="Examples",
            fap_default_deploy=True,
        )
        self.assertFalse(example_app.is_default_deployable)

    def test_u2f_manifest_relabel_and_deployable(self):
        mgr = AppManager()
        manifest_path = os.path.join(ROOT, "applications", "main", "u2f", "application.fam")
        mgr.load_manifest(manifest_path, os.path.dirname(manifest_path))

        app = mgr.get("u2f")
        self.assertEqual(app.appid, "u2f")
        self.assertEqual(app.name, "U2F / Passkeys")
        self.assertEqual(app.fap_category, "USB")
        self.assertEqual(app.fap_description, "FIDO2 CTAP2.1 passkeys and U2F over USB")
        self.assertTrue(app.fap_default_deploy)
        self.assertTrue(app.is_default_deployable)

    def test_zerofido_manifest_unbundled(self):
        mgr = AppManager()
        manifest_path = os.path.join(
            ROOT, "applications", "system", "zerofido", "application.fam"
        )
        mgr.load_manifest(manifest_path, os.path.dirname(manifest_path))

        app = mgr.get("zerofido")
        self.assertEqual(app.appid, "zerofido")
        self.assertEqual(app.fap_category, "USB")
        self.assertFalse(app.fap_default_deploy)
        self.assertFalse(app.is_default_deployable)


if __name__ == "__main__":
    unittest.main()
