"""Unit tests and RPC count regression checks for scripts/flipper/storage.py."""

import contextlib
import hashlib
import io
import posixpath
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

from flipper.storage import (
    FlipperStorage,
    FlipperStorageException,
    FlipperStorageOperations,
)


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

    def list_dir_files(self, path: str) -> dict[str, int]:
        self.counts["list_dir_files"] += 1
        normalized = path.replace("//", "/").rstrip("/") or "/"
        result: dict[str, int] = {}
        for file_path, payload in self.files.items():
            if posixpath.dirname(file_path) == normalized:
                result[posixpath.basename(file_path)] = len(payload)
        return result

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

            # Newly created directories skip exist_file and list_dir_files entirely
            self.assertEqual(storage.counts["exist_file"], 0)
            self.assertEqual(storage.counts["list_dir_files"], 0)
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

            self.assertEqual(storage.counts["exist_file"], 0)
            self.assertEqual(storage.counts["list_dir_files"], 16)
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

            # Modify 10 files with the same byte size (requires MD5 to detect change)
            for idx in range(10):
                local_path, _ = created[idx]
                local_path.write_bytes(b"UPDATED-" + bytes([idx]) * 4088)

            storage.reset_counts()
            ops.recursive_send("/ext/deploy", str(root), force=False)

            self.assertEqual(storage.counts["exist_file"], 0)
            self.assertEqual(storage.counts["list_dir_files"], 16)
            self.assertEqual(storage.counts["exist_dir"], 17)
            self.assertEqual(storage.counts["mkdir"], 0)
            self.assertEqual(storage.counts["hash_local"], 50)
            self.assertEqual(storage.counts["hash_flipper"], 50)
            self.assertEqual(storage.counts["remove"], 10)
            self.assertEqual(storage.counts["send_file"], 10)

            for local_path, remote_path in created:
                self.assertEqual(storage.files[remote_path], local_path.read_bytes())

    def test_size_changed_sync_skips_md5(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            root = Path(tmpdir)
            created = _create_tree(root)
            storage = CountingMockStorage()
            ops = FlipperStorageOperations(storage)
            ops.recursive_send("/ext/deploy", str(root), force=False)

            # Modify 10 files with different byte sizes (both shorter and longer)
            for idx in range(10):
                local_path, _ = created[idx]
                if idx == 0:
                    local_path.write_bytes(b"SHORT")
                else:
                    local_path.write_bytes(b"RESIZED-" + bytes([idx]) * (4100 + idx))

            storage.reset_counts()
            ops.recursive_send("/ext/deploy", str(root), force=False)

            self.assertEqual(storage.counts["exist_file"], 0)
            self.assertEqual(storage.counts["list_dir_files"], 16)
            self.assertEqual(storage.counts["exist_dir"], 17)
            self.assertEqual(storage.counts["mkdir"], 0)
            # Only the 40 unchanged-size files need MD5 verification
            self.assertEqual(storage.counts["hash_local"], 40)
            self.assertEqual(storage.counts["hash_flipper"], 40)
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

            self.assertEqual(storage.counts["exist_file"], 0)
            self.assertEqual(storage.counts["list_dir_files"], 16)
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
            self.assertEqual(storage.counts["exist_file"], 0)
            self.assertEqual(storage.counts["list_dir_files"], 0)
            self.assertEqual(storage.counts["exist_dir"], 3)
            self.assertEqual(storage.counts["mkdir"], 2)
            self.assertEqual(storage.counts["hash_local"], 0)
            self.assertEqual(storage.counts["hash_flipper"], 0)
            self.assertEqual(storage.counts["remove"], 0)
            self.assertEqual(storage.files["/ext/apps/Tools/app.fap"], b"fap-bytes")

            # Forced single-file overwrite into existing dir falls back to exist_file
            local_file.write_bytes(b"fap-bytes-v2")
            storage.reset_counts()
            ops.recursive_send("/ext/apps/Tools/app.fap", str(local_file), force=True)
            self.assertEqual(storage.counts["exist_file"], 1)
            self.assertEqual(storage.counts["list_dir_files"], 0)
            self.assertEqual(storage.counts["exist_dir"], 1)
            self.assertEqual(storage.counts["mkdir"], 0)
            self.assertEqual(storage.counts["hash_local"], 0)
            self.assertEqual(storage.counts["hash_flipper"], 0)
            self.assertEqual(storage.counts["remove"], 1)
            self.assertEqual(storage.files["/ext/apps/Tools/app.fap"], b"fap-bytes-v2")

    def test_mkpath_tracks_created_dirs(self):
        storage = CountingMockStorage()
        ops = FlipperStorageOperations(storage)
        verified_dirs: set[str] = set()
        created_dirs: set[str] = set()

        ops.mkpath("/ext/a/b/", verified_dirs=verified_dirs, created_dirs=created_dirs)
        self.assertEqual(verified_dirs, {"/ext", "/ext/a", "/ext/a/b"})
        self.assertEqual(created_dirs, {"/ext/a", "/ext/a/b"})

        # Calling mkpath on already-existing directory does not add it to created_dirs
        created_dirs_existing: set[str] = set()
        ops.mkpath("/ext/a/b", created_dirs=created_dirs_existing)
        self.assertEqual(created_dirs_existing, set())

    def test_direct_send_file_to_storage_fallback(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            local_file = Path(tmpdir) / "direct.bin"
            local_file.write_bytes(b"initial-data")
            storage = CountingMockStorage()
            ops = FlipperStorageOperations(storage)

            # New file without remote_files uses exist_file
            ops.send_file_to_storage("/ext/direct.bin", str(local_file), force=False)
            self.assertEqual(storage.counts["exist_file"], 1)
            self.assertEqual(storage.counts["list_dir_files"], 0)
            self.assertEqual(storage.counts["hash_flipper"], 0)
            self.assertEqual(storage.counts["send_file"], 1)

            # Unchanged file without remote_files uses exist_file + hash_flipper
            storage.reset_counts()
            ops.send_file_to_storage("/ext/direct.bin", str(local_file), force=False)
            self.assertEqual(storage.counts["exist_file"], 1)
            self.assertEqual(storage.counts["hash_local"], 1)
            self.assertEqual(storage.counts["hash_flipper"], 1)
            self.assertEqual(storage.counts["send_file"], 0)

            # Size-changed file without remote_files still uses exist_file + hash_flipper
            local_file.write_bytes(b"longer-updated-data")
            storage.reset_counts()
            ops.send_file_to_storage("/ext/direct.bin", str(local_file), force=False)
            self.assertEqual(storage.counts["exist_file"], 1)
            self.assertEqual(storage.counts["hash_local"], 1)
            self.assertEqual(storage.counts["hash_flipper"], 1)
            self.assertEqual(storage.counts["remove"], 1)
            self.assertEqual(storage.counts["send_file"], 1)
            self.assertEqual(storage.files["/ext/direct.bin"], b"longer-updated-data")

    def test_recursive_send_filenames_with_spaces(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            root = Path(tmpdir)
            spaced_file = root / "my file with spaces.txt"
            spaced_file.write_bytes(b"hello world")
            storage = CountingMockStorage()
            ops = FlipperStorageOperations(storage)

            # Fresh deploy
            ops.recursive_send("/ext/spaced", str(root), force=False)
            self.assertEqual(storage.counts["exist_file"], 0)
            self.assertEqual(storage.counts["list_dir_files"], 0)
            self.assertEqual(
                storage.files["/ext/spaced/my file with spaces.txt"], b"hello world"
            )

            # Unchanged sync
            storage.reset_counts()
            ops.recursive_send("/ext/spaced", str(root), force=False)
            self.assertEqual(storage.counts["exist_file"], 0)
            self.assertEqual(storage.counts["list_dir_files"], 1)
            self.assertEqual(storage.counts["hash_flipper"], 1)
            self.assertEqual(storage.counts["send_file"], 0)

            # Size-changed sync skips MD5
            spaced_file.write_bytes(b"hello wider world!")
            storage.reset_counts()
            ops.recursive_send("/ext/spaced", str(root), force=False)
            self.assertEqual(storage.counts["exist_file"], 0)
            self.assertEqual(storage.counts["list_dir_files"], 1)
            self.assertEqual(storage.counts["hash_local"], 0)
            self.assertEqual(storage.counts["hash_flipper"], 0)
            self.assertEqual(storage.counts["remove"], 1)
            self.assertEqual(storage.counts["send_file"], 1)
            self.assertEqual(
                storage.files["/ext/spaced/my file with spaces.txt"],
                b"hello wider world!",
            )

    def test_list_dir_files_wire_parsing(self):
        class _StubRead:
            def __init__(self, payload: bytes):
                self.payload = payload

            def until(self, eol: str = "\n", cut_eol: bool = True) -> bytes:
                return self.payload

        def _make_storage(response: bytes) -> tuple[FlipperStorage, list[str]]:
            sent: list[str] = []
            storage = FlipperStorage.__new__(FlipperStorage)
            storage.read = _StubRead(response)
            storage.send_and_wait_eol = lambda line: sent.append(line) or b""
            return storage, sent

        # Mixed files (including spaces and 0b), dirs, malformed, and non-ASCII lines
        raw = (
            b"\t[D] subdir\r\n"
            b"\t[F] simple.bin 4096b\r\n"
            b"\t[F] my file name.txt 123b\r\n"
            b"\t[F] zero.dat 0b\r\n"
            b"\t[F] \xff\xfe.bin 10b\r\n"
            b"\t[F] missing_size\r\n"
            b"\t[F] wrong_unit 42\r\n"
            b"\t[F] bad_int abcb\r\n"
            b"\tmalformed_line\r\n"
            b"\r\n"
        )
        storage, sent = _make_storage(raw)
        result = storage.list_dir_files("/ext//dolphin")
        self.assertEqual(sent, ['storage list "/ext/dolphin"\r'])
        self.assertEqual(
            result,
            {
                "simple.bin": 4096,
                "my file name.txt": 123,
                "zero.dat": 0,
            },
        )

        # Empty directory
        storage_empty, _ = _make_storage(b"\tEmpty\r\n")
        self.assertEqual(storage_empty.list_dir_files("/ext/empty"), {})

        # Storage error raises FlipperStorageException
        storage_err, _ = _make_storage(b"Storage error: file/dir not exist\r\n")
        with self.assertRaises(FlipperStorageException):
            storage_err.list_dir_files("/ext/missing")


class _SequenceRead:
    def __init__(self, responses: list[bytes]):
        self._responses = list(responses)
        self.eols: list[str] = []

    def until(self, eol: str = "\n", cut_eol: bool = True) -> bytes:
        self.eols.append(eol)
        if not self._responses:
            return b""
        return self._responses.pop(0)


class TestStorageWireParsing(unittest.TestCase):
    def _make_wire_storage(
        self, responses: list[bytes]
    ) -> tuple[FlipperStorage, list[str], _SequenceRead]:
        sent: list[str] = []
        reader = _SequenceRead(responses)
        storage = FlipperStorage.__new__(FlipperStorage)
        storage.read = reader
        storage.send_and_wait_eol = lambda line: sent.append(line) or b""
        return storage, sent, reader

    def test_list_tree_wire_parsing_and_recursion(self):
        root_response = (
            b"\t[D] sub\r\n"
            b"\t[F] report.txt 4096b\r\n"
            b"\t[F] my file.bin 12b\r\n"
            b"\t[F] \xff\xfe.bin 10b\r\n"
            b"\t[F] missing_size\r\n"
            b"\tmalformed_line\r\n"
            b"\t[X] unknown 5b\r\n"
            b"\r\n"
        )
        sub_response = b"\t[F] nested.dat 0b\r\n\tEmpty\r\n"
        storage, sent, reader = self._make_wire_storage([root_response, sub_response])

        stdout = io.StringIO()
        with contextlib.redirect_stdout(stdout):
            storage.list_tree("/ext//root")

        self.assertEqual(
            sent,
            ['storage list "/ext/root"\r', 'storage list "/ext/root/sub"\r'],
        )
        self.assertEqual(
            reader.eols,
            [FlipperStorage.CLI_PROMPT, FlipperStorage.CLI_PROMPT],
        )
        self.assertEqual(
            stdout.getvalue().splitlines(),
            [
                "/ext/root/sub",
                "/ext/root/sub/nested.dat, size 0b",
                "/ext/root/report.txt, size 4096b",
                "/ext/root/my file.bin, size 12b",
            ],
        )

    def test_list_tree_prints_storage_error(self):
        storage, sent, _ = self._make_wire_storage(
            [b"Storage error: file/dir not exist\r\n"]
        )
        stdout = io.StringIO()
        with contextlib.redirect_stdout(stdout):
            storage.list_tree("/ext/missing")

        self.assertEqual(sent, ['storage list "/ext/missing"\r'])
        self.assertEqual(stdout.getvalue().strip(), "StorageErrorCode.NOT_EXIST")

    def test_walk_wire_parsing_topdown_and_ignores_errors(self):
        root_response = (
            b"\t[D] sub\r\n"
            b"\t[F] top file.txt 123b\r\n"
            b"\t[F] \xff\xfe.bin 10b\r\n"
            b"\t[F] missing_size\r\n"
            b"\tmalformed_line\r\n"
            b"\t[X] unknown 5b\r\n"
            b"Storage error: access denied\r\n"
            b"\r\n"
        )
        sub_response = b"\t[F] child.bin 50b\r\n\tEmpty\r\n"
        storage, sent, reader = self._make_wire_storage([root_response, sub_response])

        stdout = io.StringIO()
        with contextlib.redirect_stdout(stdout):
            walked = list(storage.walk("/ext//root"))

        self.assertEqual(stdout.getvalue(), "")
        self.assertEqual(
            sent,
            ['storage list "/ext/root"\r', 'storage list "/ext/root/sub"\r'],
        )
        self.assertEqual(
            reader.eols,
            [FlipperStorage.CLI_PROMPT, FlipperStorage.CLI_PROMPT],
        )
        self.assertEqual(
            walked,
            [
                ("/ext/root", ["sub"], ["top file.txt"]),
                ("/ext/root/sub", [], ["child.bin"]),
            ],
        )

    def test_exist_wire_parsing(self):
        storage_ok, sent_ok, reader_ok = self._make_wire_storage(
            [b"File, size: 123b", b""]
        )
        self.assertTrue(storage_ok.exist("/ext/file.bin"))
        self.assertEqual(sent_ok, ['storage stat "/ext/file.bin"\r'])
        self.assertEqual(
            reader_ok.eols,
            [FlipperStorage.CLI_EOL, FlipperStorage.CLI_PROMPT],
        )

        storage_missing, sent_missing, reader_missing = self._make_wire_storage(
            [b"Storage error: file/dir not exist", b""]
        )
        self.assertFalse(storage_missing.exist("/ext/missing"))
        self.assertEqual(sent_missing, ['storage stat "/ext/missing"\r'])
        self.assertEqual(
            reader_missing.eols,
            [FlipperStorage.CLI_EOL, FlipperStorage.CLI_PROMPT],
        )

    def test_exist_dir_wire_parsing(self):
        for payload, expected in [
            (b"Directory", True),
            (b"Storage, ext", True),
            (b"File, size: 10b", False),
            (b"Storage error: file/dir not exist", False),
            (b"Storage error: invalid name/path", False),
        ]:
            storage, sent, reader = self._make_wire_storage([payload, b""])
            self.assertEqual(storage.exist_dir("/ext/dir"), expected)
            self.assertEqual(sent, ['storage stat "/ext/dir"\r'])
            self.assertEqual(
                reader.eols,
                [FlipperStorage.CLI_EOL, FlipperStorage.CLI_PROMPT],
            )

        storage_denied, _, _ = self._make_wire_storage(
            [b"Storage error: access denied", b""]
        )
        with self.assertRaises(FlipperStorageException):
            storage_denied.exist_dir("/ext/secret")

    def test_exist_file_wire_parsing(self):
        for payload, expected in [
            (b"File, size: 42b", True),
            (b"Directory", False),
            (b"Storage error: file/dir not exist", False),
        ]:
            storage, sent, reader = self._make_wire_storage([payload, b""])
            self.assertEqual(storage.exist_file("/ext/file.bin"), expected)
            self.assertEqual(sent, ['storage stat "/ext/file.bin"\r'])
            self.assertEqual(
                reader.eols,
                [FlipperStorage.CLI_EOL, FlipperStorage.CLI_PROMPT],
            )

    def test_size_wire_parsing(self):
        storage_file, sent, reader = self._make_wire_storage(
            [b"File, size: 4096b", b""]
        )
        self.assertEqual(storage_file.size("/ext/data.bin"), 4096)
        self.assertEqual(sent, ['storage stat "/ext/data.bin"\r'])
        self.assertEqual(
            reader.eols,
            [FlipperStorage.CLI_EOL, FlipperStorage.CLI_PROMPT],
        )

        storage_zero, _, _ = self._make_wire_storage([b"File, size: 0b", b""])
        self.assertEqual(storage_zero.size("/ext/empty.bin"), 0)

        storage_dir, _, _ = self._make_wire_storage([b"Directory", b""])
        with self.assertRaisesRegex(FlipperStorageException, "Not a file"):
            storage_dir.size("/ext/dir")

        storage_missing, _, _ = self._make_wire_storage(
            [b"Storage error: file/dir not exist", b""]
        )
        with self.assertRaises(FlipperStorageException):
            storage_missing.size("/ext/missing")


if __name__ == "__main__":
    unittest.main()
