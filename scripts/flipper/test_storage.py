"""Unit tests and RPC count regression checks for scripts/flipper/storage.py."""

import contextlib
import hashlib
import io
import re
import sys
import tempfile
import types
import unittest
from collections import Counter
from pathlib import Path

SCRIPTS_DIR = str(Path(__file__).resolve().parents[1])
if SCRIPTS_DIR not in sys.path:
    sys.path.insert(0, SCRIPTS_DIR)

try:
    import serial  # noqa: F401
except ModuleNotFoundError:
    serial_stub = types.ModuleType("serial")

    class _DummySerial:
        pass

    serial_stub.Serial = _DummySerial
    sys.modules["serial"] = serial_stub

from flipper.storage import FlipperStorage, FlipperStorageOperations


class _MockPort:
    def __init__(self, storage: "CountingMockStorage"):
        self._storage = storage

    def write(self, data: bytes) -> int:
        if self._storage._pending_write_path is not None:
            path = self._storage._pending_write_path
            self._storage.files[path] = self._storage.files.get(path, b"") + data
        return len(data)


class _MockBufferedRead:
    def until(self, eol: str = "\n", cut_eol: bool = True) -> bytes:
        if eol == FlipperStorage.CLI_EOL:
            return b"y"
        return b""


class CountingMockStorage(FlipperStorage):
    """In-memory FlipperStorage double that exercises real send_file logic and counts RPCs."""

    _WRITE_CHUNK_RE = re.compile(r'^storage write_chunk "(.+)" (\d+)\r$')

    def __init__(self, initial_dirs: set[str] | None = None):
        self.chunk_size = 8192
        self.port = _MockPort(self)
        self.read = _MockBufferedRead()
        self.dirs: set[str] = set(initial_dirs or {"/", "/ext"})
        self.files: dict[str, bytes] = {}
        self.counts: Counter[str] = Counter()
        self._pending_write_path: str | None = None

    def reset_counts(self) -> None:
        self.counts.clear()

    def send_and_wait_eol(self, line: str) -> bytes:
        match = self._WRITE_CHUNK_RE.match(line)
        if match:
            self._pending_write_path = match.group(1)
        return b""

    def send_file(
        self,
        filename_from: str,
        filename_to: str,
        exists: bool | None = None,
    ):
        self.counts["send_file"] += 1
        self._pending_write_path = None
        with contextlib.redirect_stdout(io.StringIO()):
            super().send_file(filename_from, filename_to, exists=exists)
        self._pending_write_path = None

    def exist_dir(self, path: str) -> bool:
        self.counts["exist_dir"] += 1
        return path in self.dirs

    def exist_file(self, path: str) -> bool:
        self.counts["exist_file"] += 1
        return path in self.files

    def mkdir(self, path: str) -> None:
        self.counts["mkdir"] += 1
        self.dirs.add(path)

    def remove(self, path: str) -> None:
        self.counts["remove"] += 1
        self.files.pop(path, None)

    def hash_local(self, filename: str) -> str:
        self.counts["hash_local"] += 1
        return super().hash_local(filename)

    def hash_flipper(self, filename: str) -> str:
        self.counts["hash_flipper"] += 1
        return hashlib.md5(self.files[filename]).hexdigest()


def _create_tree(root: Path) -> list[tuple[Path, str]]:
    """Create 50 files of 4 KB across 16 subdirectories (4 top-level x 3 nested)."""
    created: list[tuple[Path, str]] = []
    subdirs: list[Path] = []
    for i in range(4):
        top = root / f"dir_{i}"
        top.mkdir(parents=True, exist_ok=True)
        subdirs.append(top)
        for j in range(3):
            nested = top / f"sub_{j}"
            nested.mkdir(parents=True, exist_ok=True)
            subdirs.append(nested)
    assert len(subdirs) == 16

    for idx in range(50):
        target_dir = subdirs[idx % len(subdirs)]
        file_path = target_dir / f"file_{idx:02d}.bin"
        payload = bytes([(idx + k) % 256 for k in range(4096)])
        file_path.write_bytes(payload)
        rel = file_path.relative_to(root).as_posix()
        created.append((file_path, f"/ext/deploy/{rel}"))
    return created


class TestStorageSyncRpcReduction(unittest.TestCase):
    def test_fresh_deploy_rpc_counts(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            root = Path(tmpdir)
            created = _create_tree(root)
            storage = CountingMockStorage()
            ops = FlipperStorageOperations(storage)

            ops.recursive_send("/ext/deploy", str(root), force=False)

            # 1 exist_file per file (no duplicate exist_file in send_file)
            self.assertEqual(storage.counts["exist_file"], 50)
            # 2 for /ext/deploy (/ext/deploy -> /ext) + 1 per each of 16 subdirs
            self.assertEqual(storage.counts["exist_dir"], 18)
            self.assertEqual(storage.counts["mkdir"], 17)
            self.assertEqual(storage.counts["hash_local"], 0)
            self.assertEqual(storage.counts["hash_flipper"], 0)
            self.assertEqual(storage.counts["remove"], 0)
            self.assertEqual(storage.counts["send_file"], 50)

            for local_path, remote_path in created:
                self.assertEqual(storage.files[remote_path], local_path.read_bytes())

    def test_unchanged_sync_rpc_counts(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            root = Path(tmpdir)
            _create_tree(root)
            storage = CountingMockStorage()
            ops = FlipperStorageOperations(storage)
            ops.recursive_send("/ext/deploy", str(root), force=False)

            storage.reset_counts()
            ops.recursive_send("/ext/deploy", str(root), force=False)

            self.assertEqual(storage.counts["exist_file"], 50)
            self.assertEqual(storage.counts["exist_dir"], 17)
            self.assertEqual(storage.counts["mkdir"], 0)
            self.assertEqual(storage.counts["hash_local"], 50)
            self.assertEqual(storage.counts["hash_flipper"], 50)
            self.assertEqual(storage.counts["remove"], 0)
            self.assertEqual(storage.counts["send_file"], 0)

    def test_changed_sync_rpc_counts(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            root = Path(tmpdir)
            created = _create_tree(root)
            storage = CountingMockStorage()
            ops = FlipperStorageOperations(storage)
            ops.recursive_send("/ext/deploy", str(root), force=False)

            # Modify 10 files
            for idx in range(10):
                local_path, _ = created[idx]
                local_path.write_bytes(b"UPDATED-" + bytes([idx]) * 4088)

            storage.reset_counts()
            ops.recursive_send("/ext/deploy", str(root), force=False)

            self.assertEqual(storage.counts["exist_file"], 50)
            self.assertEqual(storage.counts["exist_dir"], 17)
            self.assertEqual(storage.counts["mkdir"], 0)
            self.assertEqual(storage.counts["hash_local"], 50)
            self.assertEqual(storage.counts["hash_flipper"], 50)
            self.assertEqual(storage.counts["remove"], 10)
            self.assertEqual(storage.counts["send_file"], 10)

            for local_path, remote_path in created:
                self.assertEqual(storage.files[remote_path], local_path.read_bytes())

    def test_forced_sync_skips_md5_and_duplicate_stat(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            root = Path(tmpdir)
            created = _create_tree(root)
            storage = CountingMockStorage()
            ops = FlipperStorageOperations(storage)
            ops.recursive_send("/ext/deploy", str(root), force=False)

            storage.reset_counts()
            ops.recursive_send("/ext/deploy", str(root), force=True)

            self.assertEqual(storage.counts["exist_file"], 50)
            self.assertEqual(storage.counts["exist_dir"], 17)
            self.assertEqual(storage.counts["mkdir"], 0)
            self.assertEqual(storage.counts["hash_local"], 0)
            self.assertEqual(storage.counts["hash_flipper"], 0)
            self.assertEqual(storage.counts["remove"], 50)
            self.assertEqual(storage.counts["send_file"], 50)

            for local_path, remote_path in created:
                self.assertEqual(storage.files[remote_path], local_path.read_bytes())

    def test_direct_send_file_calls(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            local_file = Path(tmpdir) / "sample.bin"
            local_file.write_bytes(b"first-version")
            storage = CountingMockStorage()

            # Direct call when remote does not exist
            storage.send_file(str(local_file), "/ext/sample.bin")
            self.assertEqual(storage.counts["exist_file"], 1)
            self.assertEqual(storage.counts["remove"], 0)
            self.assertEqual(storage.files["/ext/sample.bin"], b"first-version")

            # Direct call when remote already exists
            local_file.write_bytes(b"second-version")
            storage.reset_counts()
            storage.send_file(str(local_file), "/ext/sample.bin")
            self.assertEqual(storage.counts["exist_file"], 1)
            self.assertEqual(storage.counts["remove"], 1)
            self.assertEqual(storage.files["/ext/sample.bin"], b"second-version")

            # Fast path with exists=True skips exist_file and removes first
            local_file.write_bytes(b"third-version")
            storage.reset_counts()
            storage.send_file(str(local_file), "/ext/sample.bin", exists=True)
            self.assertEqual(storage.counts["exist_file"], 0)
            self.assertEqual(storage.counts["remove"], 1)
            self.assertEqual(storage.files["/ext/sample.bin"], b"third-version")

            # Fast path with exists=False skips exist_file and remove
            local_file.write_bytes(b"new-file")
            storage.reset_counts()
            storage.send_file(str(local_file), "/ext/other.bin", exists=False)
            self.assertEqual(storage.counts["exist_file"], 0)
            self.assertEqual(storage.counts["remove"], 0)
            self.assertEqual(storage.files["/ext/other.bin"], b"new-file")

    def test_mkpath_normalizes_trailing_slashes_and_caches(self):
        storage = CountingMockStorage()
        ops = FlipperStorageOperations(storage)
        verified_dirs: set[str] = set()

        ops.mkpath("/ext/a/b/", verified_dirs=verified_dirs)
        self.assertEqual(storage.counts["exist_dir"], 3)
        self.assertEqual(storage.counts["mkdir"], 2)
        self.assertEqual(verified_dirs, {"/ext", "/ext/a", "/ext/a/b"})

        # Equivalent paths with or without trailing slash hit cache with 0 RPCs
        storage.reset_counts()
        ops.mkpath("/ext/a/b", verified_dirs=verified_dirs)
        ops.mkpath("/ext/a/b/", verified_dirs=verified_dirs)
        self.assertEqual(storage.counts["exist_dir"], 0)
        self.assertEqual(storage.counts["mkdir"], 0)

        # Sibling stops walking up at cached /ext/a
        ops.mkpath("/ext/a/c/", verified_dirs=verified_dirs)
        self.assertEqual(storage.counts["exist_dir"], 1)
        self.assertEqual(storage.counts["mkdir"], 1)
        self.assertIn("/ext/a/c", verified_dirs)

    def test_verified_dirs_cache_is_scoped_per_recursive_send(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            root = Path(tmpdir)
            sub = root / "sub"
            sub.mkdir()
            (sub / "a.txt").write_bytes(b"hello")

            storage = CountingMockStorage()
            ops = FlipperStorageOperations(storage)

            ops.recursive_send("/ext/scoped", str(root), force=False)
            self.assertIn("/ext/scoped/sub", storage.dirs)

            # Remove remote directory between separate recursive_send calls
            storage.dirs.discard("/ext/scoped/sub")
            storage.files.pop("/ext/scoped/sub/a.txt", None)

            storage.reset_counts()
            ops.recursive_send("/ext/scoped", str(root), force=False)
            self.assertIn("/ext/scoped/sub", storage.dirs)
            self.assertEqual(storage.counts["mkdir"], 1)
            self.assertEqual(storage.files["/ext/scoped/sub/a.txt"], b"hello")

    def test_recursive_send_single_file(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            local_file = Path(tmpdir) / "app.fap"
            local_file.write_bytes(b"fap-bytes")
            storage = CountingMockStorage()
            ops = FlipperStorageOperations(storage)

            ops.recursive_send("/ext/apps/Tools/app.fap", str(local_file), force=False)
            self.assertEqual(storage.counts["exist_file"], 1)
            self.assertEqual(storage.counts["exist_dir"], 3)
            self.assertEqual(storage.counts["mkdir"], 2)
            self.assertEqual(storage.counts["hash_local"], 0)
            self.assertEqual(storage.counts["hash_flipper"], 0)
            self.assertEqual(storage.counts["remove"], 0)
            self.assertEqual(storage.files["/ext/apps/Tools/app.fap"], b"fap-bytes")

            # Forced single-file overwrite skips MD5 and duplicate exist_file
            local_file.write_bytes(b"fap-bytes-v2")
            storage.reset_counts()
            ops.recursive_send("/ext/apps/Tools/app.fap", str(local_file), force=True)
            self.assertEqual(storage.counts["exist_file"], 1)
            self.assertEqual(storage.counts["exist_dir"], 1)
            self.assertEqual(storage.counts["mkdir"], 0)
            self.assertEqual(storage.counts["hash_local"], 0)
            self.assertEqual(storage.counts["hash_flipper"], 0)
            self.assertEqual(storage.counts["remove"], 1)
            self.assertEqual(storage.files["/ext/apps/Tools/app.fap"], b"fap-bytes-v2")


if __name__ == "__main__":
    unittest.main()
