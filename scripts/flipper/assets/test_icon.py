"""Unit and regression tests for direct 1-bit bitmap conversion and parallel asset workers."""

import io
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from PIL import Image as PILImage
from PIL import ImageOps

SCRIPTS_DIR = str(Path(__file__).resolve().parents[2])
if SCRIPTS_DIR not in sys.path:
    sys.path.insert(0, SCRIPTS_DIR)

import asset_packer
from flipper.assets import dolphin, icon


def _legacy_xbm_bytes(im: PILImage.Image) -> bytes:
    with io.BytesIO() as output:
        bw = ImageOps.invert(im.convert("1"))
        bw.save(output, format="XBM")
        xbm = output.getvalue()
    f = io.StringIO(xbm.decode().strip())
    f.readline()  # width
    f.readline()  # height
    data = f.read().strip().replace("\n", "").replace(" ", "").split("=")[1][:-1]
    data_str = data[1:-1].replace(",", " ").replace("0x", "")
    return bytes(bytearray.fromhex(data_str))


class DirectBitmapConversionTest(unittest.TestCase):
    def test_non_byte_aligned_widths_match_xbm(self):
        widths = (1, 2, 3, 7, 8, 9, 15, 16, 17, 31, 33)
        heights = (1, 3, 7)
        modes = (
            ("1", 0),
            ("1", 1),
            ("L", 0),
            ("L", 255),
            ("RGB", (0, 0, 0)),
            ("RGB", (255, 255, 255)),
            ("RGBA", (0, 0, 0, 255)),
            ("RGBA", (255, 255, 255, 255)),
        )
        for width in widths:
            for height in heights:
                for mode, color in modes:
                    im = PILImage.new(mode, (width, height), color)
                    if width > 1 and height > 1:
                        pattern = PILImage.new("L", (width, height), 0)
                        for y in range(height):
                            for x in range(width):
                                pattern.putpixel(
                                    (x, y), 255 if (x * 3 + y) % 2 == 0 else 0
                                )
                        im = pattern.convert(mode)
                    expected = _legacy_xbm_bytes(im)
                    actual = icon.image_to_xbm_bytes(im)
                    self.assertEqual(
                        actual,
                        expected,
                        f"Mismatch for width={width}, height={height}, mode={mode}, color={color}",
                    )

    def test_no_xbm_roundtrip_regression(self):
        with tempfile.TemporaryDirectory() as tmp:
            png_path = Path(tmp) / "sample.png"
            im = PILImage.new("1", (15, 9), 0)
            for y in range(9):
                for x in range(15):
                    im.putpixel((x, y), (x + y) % 2)
            im.save(png_path)

            orig_save = PILImage.Image.save

            def _forbid_xbm_save(self_im, fp, format=None, **params):
                if format and str(format).upper() == "XBM":
                    raise AssertionError("XBM text round-trip must not be used")
                return orig_save(self_im, fp, format=format, **params)

            with mock.patch.object(PILImage.Image, "save", _forbid_xbm_save):
                img = icon.file2image(str(png_path))
                bm = asset_packer.convert_bm(png_path)

            self.assertEqual(img.width, 15)
            self.assertEqual(img.height, 9)
            self.assertEqual(img.data, bm)

    def test_is_processing_slow_removed(self):
        self.assertFalse(hasattr(icon.ImageTools, "is_processing_slow"))

    def test_convert_cli_fallback_when_pillow_missing(self):
        sample_xbm = (
            b"#define sample_width 9\n"
            b"#define sample_height 2\n"
            b"static char sample_bits[] = {\n"
            b"  0x55, 0x01, 0xaa, 0x00 };\n"
        )
        tools = icon.ImageTools()
        with (
            mock.patch.dict(sys.modules, {"PIL": None, "PIL.Image": None}),
            mock.patch.object(
                subprocess, "check_output", return_value=sample_xbm
            ) as mock_run,
        ):
            width, height, raw = tools.png2raw("dummy.png")

        mock_run.assert_called_once_with(["convert", "dummy.png", "xbm:-"])
        self.assertEqual((width, height), (9, 2))
        self.assertEqual(raw, bytes([0x55, 0x01, 0xAA, 0x00]))


class StandaloneAssetPackerTest(unittest.TestCase):
    def test_standalone_asset_packer_outside_repo(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            standalone_script = tmp_path / "asset_packer.py"
            shutil.copyfile(Path(SCRIPTS_DIR) / "asset_packer.py", standalone_script)

            pack_src = tmp_path / "packs" / "TestPack"
            anim_dir = pack_src / "Anims" / "DemoAnim"
            anim_dir.mkdir(parents=True)
            (pack_src / "Anims" / "manifest.txt").write_text(
                "Filetype: Flipper Animation Manifest\nVersion: 1\n\nName: DemoAnim\n",
                encoding="utf-8",
            )
            (anim_dir / "meta.txt").write_text(
                "Filetype: Flipper Animation\nVersion: 1\n", encoding="utf-8"
            )
            for idx in range(4):
                im = PILImage.new("1", (15, 7), idx % 2)
                im.save(anim_dir / f"frame_{idx}.png")

            anim_icon_dir = pack_src / "Icons" / "Main" / "Spin"
            anim_icon_dir.mkdir(parents=True)
            (anim_icon_dir / "frame_rate").write_text("4\n", encoding="utf-8")
            for idx in range(3):
                im = PILImage.new("1", (9, 9), 0)
                im.putpixel((idx, idx), 1)
                im.save(anim_icon_dir / f"frame_{idx}.png")

            static_icon = pack_src / "Icons" / "Main" / "static_icon.png"
            PILImage.new("1", (7, 5), 1).save(static_icon)

            out_dir = tmp_path / "out"
            env = {k: v for k, v in os.environ.items() if k != "PYTHONPATH"}
            code = (
                "import sys; sys.path = [p for p in sys.path if 'Flipware' not in p]; "
                f"sys.path.insert(0, {str(tmp_path)!r}); "
                "import asset_packer; "
                f"asset_packer.pack({str(tmp_path / 'packs')!r}, {str(out_dir)!r}, lambda _: None)"
            )
            result = subprocess.run(
                [sys.executable, "-c", code],
                cwd=str(tmp_path),
                env=env,
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(
                result.returncode,
                0,
                f"Standalone asset_packer failed: {result.stderr}",
            )

            # Verify outputs exist and match in-repo conversion
            for idx in range(4):
                bm_path = (
                    out_dir / "TestPack" / "Anims" / "DemoAnim" / f"frame_{idx}.bm"
                )
                self.assertTrue(bm_path.is_file())
                self.assertEqual(
                    bm_path.read_bytes(),
                    icon.file2image(str(anim_dir / f"frame_{idx}.png")).data,
                )
            self.assertTrue(
                (out_dir / "TestPack" / "Icons" / "Main" / "Spin" / "meta").is_file()
            )
            for idx in range(3):
                bm_path = (
                    out_dir
                    / "TestPack"
                    / "Icons"
                    / "Main"
                    / "Spin"
                    / f"frame_{idx:02}.bm"
                )
                self.assertTrue(bm_path.is_file())
                self.assertEqual(
                    bm_path.read_bytes(),
                    icon.file2image(str(anim_icon_dir / f"frame_{idx}.png")).data,
                )
            bmx_path = out_dir / "TestPack" / "Icons" / "Main" / "static_icon.bmx"
            self.assertTrue(bmx_path.is_file())
            self.assertEqual(
                bmx_path.read_bytes(), asset_packer.convert_bmx(static_icon)
            )


class DolphinParallelOrderTest(unittest.TestCase):
    def test_dolphin_manifest_preserves_frame_order(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "src"
            out = Path(tmp) / "out"
            anim_dir = src / "AnimA"
            anim_dir.mkdir(parents=True)
            (src / "manifest.txt").write_text(
                "Filetype: Flipper Animation Manifest\n"
                "Version: 1\n\n"
                "Name: AnimA\n"
                "Min butthurt: 0\n"
                "Max butthurt: 14\n"
                "Min level: 1\n"
                "Max level: 30\n"
                "Weight: 3\n",
                encoding="utf-8",
            )
            (anim_dir / "meta.txt").write_text(
                "Filetype: Flipper Animation\n"
                "Version: 1\n\n"
                "Width: 9\n"
                "Height: 5\n"
                "Passive frames: 4\n"
                "Active frames: 0\n"
                "Frames order: 0 1 2 3\n"
                "Active cycles: 0\n"
                "Frame rate: 2\n"
                "Duration: 10\n"
                "Active cooldown: 0\n\n"
                "Bubble slots: 0\n",
                encoding="utf-8",
            )
            expected = []
            for idx in range(4):
                im = PILImage.new("1", (9, 5), 0)
                im.putpixel((idx, 0), 1)
                frame_path = anim_dir / f"frame_{idx}.png"
                im.save(frame_path)
                expected.append(icon.file2image(str(frame_path)).data)

            manifest = dolphin.DolphinManifest()
            manifest.load(str(src))
            manifest.save(str(out), None)

            for idx, exp_bytes in enumerate(expected):
                self.assertEqual(
                    (out / "AnimA" / f"frame_{idx}.bm").read_bytes(), exp_bytes
                )


if __name__ == "__main__":
    unittest.main()
