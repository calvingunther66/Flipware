"""Unit tests for scripts/flipper/assets/tarball.py."""

import gzip
import importlib
import os
import subprocess
import sys
import tarfile
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock

SCRIPTS_DIR = str(Path(__file__).resolve().parents[2])
if SCRIPTS_DIR not in sys.path:
    sys.path.insert(0, SCRIPTS_DIR)

from flipper.assets import tarball
from flipper.assets.heatshrink_stream import HeatshrinkDataStreamHeader
from flipper.assets.tarball import (
    compress_tree_tarball,
    create_gzip_tarball,
    make_tar_sanitizer_filter,
    tar_sanitizer_filter,
)


def _make_sample_tree(root: Path) -> None:
    (root / "sub").mkdir(parents=True)
    (root / "hello.py").write_text("print('hello')\n", encoding="utf-8")
    (root / "my__pycache__name.py").write_text("x = 1\n", encoding="utf-8")
    (root / "sub" / "mod.py").write_text("y = 2\n", encoding="utf-8")
    (root / "stale.pyc").write_bytes(b"\x00\x01\x02")
    (root / "old.pyo").write_bytes(b"\x03\x04\x05")
    pycache = root / "sub" / "__pycache__"
    pycache.mkdir()
    (pycache / "mod.cpython-312.pyc").write_bytes(b"\x06\x07\x08")


class TarballTest(unittest.TestCase):
    def test_import_without_heatshrink2(self):
        with mock.patch.dict(sys.modules, {"heatshrink2": None}):
            reloaded = importlib.reload(tarball)
            self.assertEqual(reloaded.FLIPPER_TAR_FORMAT, tarfile.USTAR_FORMAT)
            self.assertNotIn("heatshrink2", reloaded.__dict__)

    def test_tar_sanitizer_filter_normalizes_metadata(self):
        dir_info = tarfile.TarInfo("scripts/sub")
        dir_info.type = tarfile.DIRTYPE
        dir_info.uid = 1000
        dir_info.gid = 1000
        dir_info.mtime = 123456789
        dir_info.uname = "alice"
        dir_info.gname = "staff"
        dir_info.mode = 0o700

        sanitized_dir = tar_sanitizer_filter(dir_info)
        self.assertIs(sanitized_dir, dir_info)
        self.assertEqual(sanitized_dir.uid, 0)
        self.assertEqual(sanitized_dir.gid, 0)
        self.assertEqual(sanitized_dir.mtime, 0)
        self.assertEqual(sanitized_dir.uname, "furippa")
        self.assertEqual(sanitized_dir.gname, "furippa")
        self.assertEqual(sanitized_dir.mode, 0o40755)

        file_info = tarfile.TarInfo("scripts/__pycache__/mod.pyc")
        file_info.type = tarfile.REGTYPE
        file_info.uid = 1000
        file_info.gid = 1000
        file_info.mtime = 987654321
        file_info.uname = "bob"
        file_info.gname = "wheel"
        file_info.mode = 0o755

        sanitized_file = tar_sanitizer_filter(file_info)
        self.assertIsNotNone(sanitized_file)
        self.assertEqual(sanitized_file.uid, 0)
        self.assertEqual(sanitized_file.gid, 0)
        self.assertEqual(sanitized_file.mtime, 0)
        self.assertEqual(sanitized_file.uname, "furippa")
        self.assertEqual(sanitized_file.gname, "furippa")
        self.assertEqual(sanitized_file.mode, 0o644)

    def test_make_tar_sanitizer_filter_default_keeps_bytecode(self):
        flt = make_tar_sanitizer_filter(exclude_pycache=False)
        for name in (
            "__pycache__",
            "scripts/__pycache__/foo.pyc",
            "scripts/foo.pyc",
            "scripts/foo.pyo",
        ):
            info = tarfile.TarInfo(name)
            result = flt(info)
            self.assertIsNotNone(result)
            self.assertEqual(result.uname, "furippa")

    def test_make_tar_sanitizer_filter_excludes_bytecode(self):
        flt = make_tar_sanitizer_filter(exclude_pycache=True)
        for excluded in (
            "__pycache__",
            "scripts/__pycache__",
            "scripts/__pycache__/mod.cpython-312.pyc",
            "scripts/mod.pyc",
            "scripts/mod.pyo",
        ):
            info = tarfile.TarInfo(excluded)
            self.assertIsNone(flt(info), f"Expected {excluded} to be excluded")

        for kept, entry_type, expected_mode in (
            ("scripts/mod.py", tarfile.REGTYPE, 0o644),
            ("scripts/my__pycache__name.py", tarfile.REGTYPE, 0o644),
            ("scripts/sub", tarfile.DIRTYPE, 0o40755),
        ):
            info = tarfile.TarInfo(kept)
            info.type = entry_type
            info.uid = 500
            info.gid = 500
            info.mtime = 12345
            result = flt(info)
            self.assertIsNotNone(result, f"Expected {kept} to be kept")
            self.assertEqual(result.uid, 0)
            self.assertEqual(result.gid, 0)
            self.assertEqual(result.mtime, 0)
            self.assertEqual(result.uname, "furippa")
            self.assertEqual(result.gname, "furippa")
            self.assertEqual(result.mode, expected_mode)

    def test_create_gzip_tarball_deterministic_and_excludes_pycache(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            src = tmp_path / "src"
            _make_sample_tree(src)

            out1 = tmp_path / "out1.tgz"
            out2 = tmp_path / "out2.tgz"

            create_gzip_tarball(
                str(src), str(out1), arcname="scripts", exclude_pycache=True
            )
            os.utime(src / "hello.py", (1_700_000_000, 1_700_000_000))
            create_gzip_tarball(
                str(src), str(out2), arcname="scripts", exclude_pycache=True
            )

            data1 = out1.read_bytes()
            data2 = out2.read_bytes()
            self.assertEqual(data1, data2)
            # Gzip header mtime (bytes 4..8) must be zero for determinism
            self.assertEqual(data1[4:8], b"\x00\x00\x00\x00")

            raw_tar = gzip.decompress(data1)
            # USTAR magic in first tar header at bytes 257..263
            self.assertEqual(raw_tar[257:263], b"ustar\x00")

            with tarfile.open(out1, "r:gz") as tar:
                members = tar.getmembers()
                names = [m.name for m in members]
                self.assertEqual(
                    names,
                    [
                        "scripts",
                        "scripts/hello.py",
                        "scripts/my__pycache__name.py",
                        "scripts/sub",
                        "scripts/sub/mod.py",
                    ],
                )
                for member in members:
                    self.assertEqual(member.uid, 0)
                    self.assertEqual(member.gid, 0)
                    self.assertEqual(member.mtime, 0)
                    self.assertEqual(member.uname, "furippa")
                    self.assertEqual(member.gname, "furippa")
                    expected_mode = 0o755 if member.isdir() else 0o644
                    self.assertEqual(member.mode, expected_mode)

    def test_cli_entrypoint_stdlib_only(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            src = tmp_path / "src"
            _make_sample_tree(src)
            out = tmp_path / "scripts.tgz"

            env = os.environ.copy()
            env["PYTHONPATH"] = SCRIPTS_DIR
            result = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    "-m",
                    "flipper.assets.tarball",
                    str(src),
                    str(out),
                    "--arcname",
                    "scripts",
                    "--exclude-pycache",
                ],
                env=env,
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(
                result.returncode,
                0,
                f"CLI failed: stdout={result.stdout!r}, stderr={result.stderr!r}",
            )

            with tarfile.open(out, "r:gz") as tar:
                names = tar.getnames()
                self.assertIn("scripts/hello.py", names)
                self.assertIn("scripts/sub/mod.py", names)
                for name in names:
                    self.assertNotIn("__pycache__", name.split("/"))
                    self.assertFalse(name.endswith((".pyc", ".pyo")))

    def test_compress_tree_tarball_gzip_and_plain_without_heatshrink2(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            src = tmp_path / "src"
            _make_sample_tree(src)

            gz_out = tmp_path / "res.tar.gz"
            plain_out = tmp_path / "res.tar"

            src_len, gz_len = compress_tree_tarball(str(src), str(gz_out))
            self.assertGreater(src_len, 0)
            self.assertEqual(gz_len, gz_out.stat().st_size)
            self.assertEqual(gz_out.read_bytes()[4:8], b"\x00\x00\x00\x00")

            src_len2, plain_len = compress_tree_tarball(str(src), str(plain_out))
            self.assertEqual(src_len2, plain_len)
            self.assertEqual(plain_len, plain_out.stat().st_size)

    def test_compress_tree_tarball_ths_lazy_imports_heatshrink2(self):
        fake_hs = types.ModuleType("heatshrink2")
        calls = []

        def _fake_compress(data, window_sz2, lookahead_sz2):
            calls.append((len(data), window_sz2, lookahead_sz2))
            return b"COMPRESSED"

        fake_hs.compress = _fake_compress

        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            src = tmp_path / "src"
            src.mkdir()
            (src / "a.txt").write_text("abc", encoding="utf-8")
            ths_out = tmp_path / "res.ths"

            with mock.patch.dict(sys.modules, {"heatshrink2": fake_hs}):
                src_len, comp_len = compress_tree_tarball(
                    str(src), str(ths_out), hs_window=12, hs_lookahead=5
                )

            self.assertEqual(len(calls), 1)
            self.assertEqual(calls[0], (src_len, 12, 5))
            expected_header = HeatshrinkDataStreamHeader(12, 5).pack()
            self.assertEqual(ths_out.read_bytes(), expected_header + b"COMPRESSED")
            self.assertEqual(comp_len, len(expected_header) + len(b"COMPRESSED"))


if __name__ == "__main__":
    unittest.main()
