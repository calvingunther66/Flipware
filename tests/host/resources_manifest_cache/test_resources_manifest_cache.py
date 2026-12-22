import json
import logging
import os
import shutil
import sys
import tempfile
import types
import unittest
from unittest import mock

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
SCRIPTS_DIR = os.path.join(ROOT, "scripts")
if SCRIPTS_DIR not in sys.path:
    sys.path.insert(0, SCRIPTS_DIR)


def _ensure_colorlog_stub():
    try:
        import colorlog  # noqa: F401

        return
    except ImportError:
        pass

    colorlog_mod = types.ModuleType("colorlog")
    colorlog_mod.getLogger = logging.getLogger
    colorlog_mod.StreamHandler = logging.StreamHandler

    class ColoredFormatter(logging.Formatter):
        def __init__(self, fmt=None, log_colors=None, **kwargs):
            super().__init__(fmt="%(levelname)s %(message)s")

    colorlog_mod.ColoredFormatter = ColoredFormatter
    sys.modules["colorlog"] = colorlog_mod


def _ensure_scons_stubs():
    try:
        import SCons.Node.FS  # noqa: F401

        return
    except ImportError:
        pass

    scons_mod = types.ModuleType("SCons")
    action_mod = types.ModuleType("SCons.Action")
    builder_mod = types.ModuleType("SCons.Builder")
    errors_mod = types.ModuleType("SCons.Errors")
    node_mod = types.ModuleType("SCons.Node")
    fs_mod = types.ModuleType("SCons.Node.FS")

    class Action:
        def __init__(self, action, cmdstr=None):
            self.action = action
            self.cmdstr = cmdstr

    class Builder:
        def __init__(self, action=None, emitter=None):
            self.action = action
            self.emitter = emitter

    class StopError(Exception):
        pass

    class _BaseNode:
        def __init__(self, path):
            self.path = path
            self.abspath = os.path.abspath(path)
            self.name = os.path.basename(self.abspath)

        def get_path(self, other=None):
            if other is None:
                return self.path
            return os.path.relpath(self.abspath, other.abspath)

        def __str__(self):
            return self.path

    class File(_BaseNode):
        pass

    class Dir(_BaseNode):
        def File(self, relpath):
            return File(os.path.join(self.abspath, relpath))

        def Dir(self, relpath):
            return Dir(os.path.join(self.abspath, relpath))

    action_mod.Action = Action
    builder_mod.Builder = Builder
    errors_mod.StopError = StopError
    fs_mod.Dir = Dir
    fs_mod.File = File
    node_mod.FS = fs_mod
    scons_mod.Action = action_mod
    scons_mod.Builder = builder_mod
    scons_mod.Errors = errors_mod
    scons_mod.Node = node_mod

    sys.modules["SCons"] = scons_mod
    sys.modules["SCons.Action"] = action_mod
    sys.modules["SCons.Builder"] = builder_mod
    sys.modules["SCons.Errors"] = errors_mod
    sys.modules["SCons.Node"] = node_mod
    sys.modules["SCons.Node.FS"] = fs_mod


_ensure_scons_stubs()

from SCons.Node.FS import Dir, File  # noqa: E402
from fbt_tools import fbt_resources  # noqa: E402
from flipper.assets import manifest as manifest_mod  # noqa: E402
from flipper.assets.manifest import Manifest  # noqa: E402


def _write_file(path, content, mtime_ns=None):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    mode = "wb" if isinstance(content, bytes) else "w"
    with open(path, mode) as fd:
        fd.write(content)
    if mtime_ns is not None:
        os.utime(path, ns=(mtime_ns, mtime_ns))


class _FakeEnv(dict):
    def __init__(self, **kwargs):
        super().__init__(**kwargs)
        self.glob_calls = 0

    def Dir(self, path):
        if isinstance(path, Dir):
            return path
        return Dir(path)

    def File(self, path):
        if isinstance(path, File):
            return path
        return File(path)

    def GlobRecursive(self, pattern, root_dir):
        self.glob_calls += 1
        results = []
        for root, _, files in os.walk(root_dir.abspath):
            for filename in sorted(files):
                results.append(File(os.path.join(root, filename)))
        return results

    def SetDefault(self, **kwargs):
        for key, value in kwargs.items():
            self.setdefault(key, value)

    def Append(self, **kwargs):
        for key, value in kwargs.items():
            if key in self and isinstance(self[key], dict) and isinstance(value, dict):
                self[key].update(value)
            else:
                self[key] = value


class _FakeApp:
    def __init__(self, appdir, resources=None):
        self._appdir = Dir(appdir)
        self.resources = resources


class _FakeAppArtifacts:
    def __init__(self, app, compact_path, dist_paths):
        self.app = app
        self.compact = File(compact_path)
        self.dist_entries = [(True, dist_path) for dist_path in dist_paths]


class _FakeExtApps:
    def __init__(self, application_map):
        self.application_map = application_map


class _FakeAppBuild:
    def __init__(self, apps):
        self.apps = apps


class TestIncrementalResourcesSync(unittest.TestCase):
    def setUp(self):
        self.tmpdir = tempfile.mkdtemp(prefix="flipware_res_test_")
        self.src_dir = os.path.join(self.tmpdir, "src")
        self.build_dir = os.path.join(self.tmpdir, "build")
        self.resources_root = os.path.join(self.build_dir, "resources")
        os.makedirs(self.src_dir)
        os.makedirs(self.build_dir)

    def tearDown(self):
        shutil.rmtree(self.tmpdir, ignore_errors=True)

    def _make_env(self, apps_map, extra_dist):
        return _FakeEnv(
            RESOURCES_ROOT=self.resources_root,
            FW_EXTAPPS=_FakeExtApps(apps_map),
            APPBUILD=_FakeAppBuild([]),
            _EXTRA_DIST=extra_dist,
            VERBOSE=False,
        )

    def test_single_glob_recursive_pass_and_incremental_sync(self):
        # Set up two external apps, one with resources, plus dolphin dir and lfrfid.slot
        app1_dir = os.path.join(self.src_dir, "app1")
        _write_file(
            os.path.join(app1_dir, "resources", "apps_data", "app1", "cfg.txt"),
            b"config-v1",
            mtime_ns=1_700_000_000_000_000_000,
        )
        fap1 = os.path.join(self.src_dir, "app1.fap")
        _write_file(fap1, b"fap1-v1", mtime_ns=1_700_000_001_000_000_000)

        app2_dir = os.path.join(self.src_dir, "app2")
        os.makedirs(app2_dir, exist_ok=True)
        fap2 = os.path.join(self.src_dir, "app2.fap")
        _write_file(fap2, b"fap2-v1", mtime_ns=1_700_000_002_000_000_000)

        dolphin_dir = os.path.join(self.src_dir, "dolphin")
        _write_file(
            os.path.join(dolphin_dir, "manifest.txt"),
            b"dolphin-manifest",
            mtime_ns=1_700_000_003_000_000_000,
        )
        _write_file(
            os.path.join(dolphin_dir, "L1_Anim", "frame_0.bm"),
            b"frame-bytes",
            mtime_ns=1_700_000_004_000_000_000,
        )

        slot_file = os.path.join(self.src_dir, "lfrfid.slot")
        _write_file(slot_file, b"slot-v1", mtime_ns=1_700_000_005_000_000_000)

        apps_map = {
            "app1": _FakeAppArtifacts(
                _FakeApp(app1_dir, resources="resources"),
                fap1,
                ["apps/Tools/app1.fap"],
            ),
            "app2": _FakeAppArtifacts(
                _FakeApp(app2_dir, resources=None),
                fap2,
                ["apps/Tools/app2.fap"],
            ),
        }
        extra_dist = [
            Dir(dolphin_dir),
            (File(slot_file), "apps_data/slots/lfrfid.slot"),
        ]
        env = self._make_env(apps_map, extra_dist)
        target = [File(os.path.join(self.resources_root, "Manifest"))]

        # First (clean) pass
        with mock.patch(
            (
                "scripts.fbt_tools.fbt_resources.shutil.copy2"
                if "scripts.fbt_tools.fbt_resources" in sys.modules
                else "fbt_tools.fbt_resources.shutil.copy2"
            ),
            wraps=shutil.copy2,
        ) as copy_spy:
            emitted_target, emitted_source = fbt_resources._resources_dist_emitter(
                target, [], env
            )
            self.assertEqual(env.glob_calls, 1)
            fbt_resources._resources_dist_action(emitted_target, emitted_source, env)
            # GlobRecursive must NOT be called a second time in the action
            self.assertEqual(env.glob_calls, 1)
            self.assertEqual(copy_spy.call_count, 6)

        # Write a Manifest file to verify it is preserved across incremental sync
        manifest_path = os.path.join(self.resources_root, "Manifest")
        _write_file(manifest_path, "V:0\nT:123\n")

        # Modify only lfrfid.slot
        _write_file(slot_file, b"slot-v2-updated", mtime_ns=1_700_000_010_000_000_000)
        env2 = self._make_env(apps_map, extra_dist)
        with mock.patch.object(
            fbt_resources.shutil, "copy2", wraps=shutil.copy2
        ) as copy_spy:
            emitted_target, emitted_source = fbt_resources._resources_dist_emitter(
                target, [], env2
            )
            self.assertEqual(env2.glob_calls, 1)
            fbt_resources._resources_dist_action(emitted_target, emitted_source, env2)
            self.assertEqual(env2.glob_calls, 1)
            self.assertEqual(copy_spy.call_count, 1)
            copied_src, copied_dst = copy_spy.call_args[0]
            self.assertEqual(os.path.abspath(copied_src), os.path.abspath(slot_file))
            self.assertTrue(
                copied_dst.endswith(os.path.join("apps_data", "slots", "lfrfid.slot"))
            )

        self.assertTrue(os.path.exists(manifest_path))
        with open(
            os.path.join(self.resources_root, "apps_data", "slots", "lfrfid.slot"), "rb"
        ) as fd:
            self.assertEqual(fd.read(), b"slot-v2-updated")

    def test_stale_file_and_empty_dir_removal_preserves_manifest(self):
        fap1 = os.path.join(self.src_dir, "app1.fap")
        fap2 = os.path.join(self.src_dir, "app2.fap")
        _write_file(fap1, b"fap1", mtime_ns=1_700_000_001_000_000_000)
        _write_file(fap2, b"fap2", mtime_ns=1_700_000_002_000_000_000)

        apps_map = {
            "app1": _FakeAppArtifacts(
                _FakeApp(self.src_dir), fap1, ["apps/Tools/app1.fap"]
            ),
            "app2": _FakeAppArtifacts(
                _FakeApp(self.src_dir), fap2, ["apps/Games/app2.fap"]
            ),
        }
        target = [File(os.path.join(self.resources_root, "Manifest"))]

        env1 = self._make_env(apps_map, [])
        t, s = fbt_resources._resources_dist_emitter(target, [], env1)
        fbt_resources._resources_dist_action(t, s, env1)

        manifest_path = os.path.join(self.resources_root, "Manifest")
        _write_file(manifest_path, "V:0\nT:1\n")

        # Remove app2 completely (its parent dir apps/Games becomes empty)
        del apps_map["app2"]
        env2 = self._make_env(apps_map, [])
        t, s = fbt_resources._resources_dist_emitter(target, [], env2)
        fbt_resources._resources_dist_action(t, s, env2)

        self.assertTrue(os.path.exists(manifest_path))
        self.assertTrue(
            os.path.exists(
                os.path.join(self.resources_root, "apps", "Tools", "app1.fap")
            )
        )
        self.assertFalse(
            os.path.exists(
                os.path.join(self.resources_root, "apps", "Games", "app2.fap")
            )
        )
        self.assertFalse(
            os.path.exists(os.path.join(self.resources_root, "apps", "Games"))
        )

    def test_dir_incremental_sync_and_type_transitions(self):
        packs_dir = os.path.join(self.src_dir, "asset_packs")
        empty_sub = os.path.join(packs_dir, "EmptyPack", "Anims")
        os.makedirs(empty_sub, exist_ok=True)
        pack_file_1 = os.path.join(packs_dir, "PackA", "Icons", "icon1.bm")
        pack_file_2 = os.path.join(packs_dir, "PackA", "Icons", "icon2.bm")
        _write_file(pack_file_1, b"icon1-v1", mtime_ns=1_700_000_001_000_000_000)
        _write_file(pack_file_2, b"icon2-v1", mtime_ns=1_700_000_002_000_000_000)

        target = [File(os.path.join(self.resources_root, "Manifest"))]
        env1 = self._make_env({}, [Dir(packs_dir)])
        t, s = fbt_resources._resources_dist_emitter(target, [], env1)
        fbt_resources._resources_dist_action(t, s, env1)

        self.assertTrue(
            os.path.isdir(
                os.path.join(self.resources_root, "asset_packs", "EmptyPack", "Anims")
            )
        )

        # Modify only icon2.bm inside Dir entry
        _write_file(pack_file_2, b"icon2-v2", mtime_ns=1_700_000_009_000_000_000)
        env2 = self._make_env({}, [Dir(packs_dir)])
        with mock.patch.object(
            fbt_resources.shutil, "copy2", wraps=shutil.copy2
        ) as copy_spy:
            t, s = fbt_resources._resources_dist_emitter(target, [], env2)
            fbt_resources._resources_dist_action(t, s, env2)
            self.assertEqual(copy_spy.call_count, 1)
            self.assertTrue(copy_spy.call_args[0][0].endswith("icon2.bm"))

        # Simulate a stale file where a directory is expected, and a stale dir where a file is expected
        conflict_dir = os.path.join(
            self.resources_root, "asset_packs", "EmptyPack", "Anims"
        )
        os.rmdir(conflict_dir)
        _write_file(conflict_dir, b"stale-file")

        conflict_file = os.path.join(
            self.resources_root, "asset_packs", "PackA", "Icons", "icon1.bm"
        )
        os.unlink(conflict_file)
        os.makedirs(conflict_file)
        _write_file(os.path.join(conflict_file, "nested"), b"stale-nested")

        env3 = self._make_env({}, [Dir(packs_dir)])
        t, s = fbt_resources._resources_dist_emitter(target, [], env3)
        fbt_resources._resources_dist_action(t, s, env3)
        self.assertTrue(os.path.isdir(conflict_dir))
        self.assertTrue(os.path.isfile(conflict_file))

    def test_builder_registers_hash_cache_in_build_dir(self):
        env = _FakeEnv(VERBOSE=False)
        fbt_resources.generate(env)
        self.assertEqual(
            env["RESOURCES_HASH_CACHE"], "${BUILD_DIR}/resources_md5_cache.json"
        )
        builder = env["BUILDERS"]["ManifestBuilder"]
        manifest_cmd = builder.action[1].action[0]
        self.assertIn("--hash-cache=${RESOURCES_HASH_CACHE}", manifest_cmd)


class TestManifestMd5Cache(unittest.TestCase):
    def setUp(self):
        self.tmpdir = tempfile.mkdtemp(prefix="flipware_manifest_test_")
        self.resources_root = os.path.join(self.tmpdir, "resources")
        self.cache_path = os.path.join(self.tmpdir, "resources_md5_cache.json")
        os.makedirs(self.resources_root)

    def tearDown(self):
        shutil.rmtree(self.tmpdir, ignore_errors=True)

    def _manifest_text(
        self, directory, timestamp_value=1700000000, hash_cache_path=None
    ):
        m = Manifest(timestamp_value)
        m.create(directory, hash_cache_path=hash_cache_path)
        return "".join(record.toLine() for record in m.records)

    def test_cache_hit_and_invalidation_on_size_and_mtime(self):
        file_a = os.path.join(self.resources_root, "apps", "Tools", "a.fap")
        file_b = os.path.join(self.resources_root, "apps_data", "slots", "lfrfid.slot")
        _write_file(file_a, b"aaaa", mtime_ns=1_700_000_000_000_000_000)
        _write_file(file_b, b"bbbb", mtime_ns=1_700_000_000_000_000_000)

        baseline = self._manifest_text(self.resources_root)

        # Cold cache: hashes both files
        with mock.patch.object(
            manifest_mod, "file_md5", wraps=manifest_mod.file_md5
        ) as md5_spy:
            cached_first = self._manifest_text(
                self.resources_root, hash_cache_path=self.cache_path
            )
            self.assertEqual(md5_spy.call_count, 2)
        self.assertEqual(cached_first, baseline)
        self.assertTrue(os.path.exists(self.cache_path))

        # Warm cache with no changes: zero file_md5 calls
        with mock.patch.object(
            manifest_mod, "file_md5", wraps=manifest_mod.file_md5
        ) as md5_spy:
            cached_second = self._manifest_text(
                self.resources_root, hash_cache_path=self.cache_path
            )
            self.assertEqual(md5_spy.call_count, 0)
        self.assertEqual(cached_second, baseline)

        # Invalidate by mtime_ns change (same size, different content)
        _write_file(file_b, b"cccc", mtime_ns=1_700_000_000_123_456_789)
        with mock.patch.object(
            manifest_mod, "file_md5", wraps=manifest_mod.file_md5
        ) as md5_spy:
            cached_mtime = self._manifest_text(
                self.resources_root, hash_cache_path=self.cache_path
            )
            self.assertEqual(md5_spy.call_count, 1)
        self.assertEqual(cached_mtime, self._manifest_text(self.resources_root))

        # Invalidate by size change (force identical mtime_ns)
        _write_file(file_a, b"aaaa-longer", mtime_ns=1_700_000_000_000_000_000)
        with mock.patch.object(
            manifest_mod, "file_md5", wraps=manifest_mod.file_md5
        ) as md5_spy:
            cached_size = self._manifest_text(
                self.resources_root, hash_cache_path=self.cache_path
            )
            self.assertEqual(md5_spy.call_count, 1)
        self.assertEqual(cached_size, self._manifest_text(self.resources_root))

    def test_prunes_removed_files_from_cache(self):
        file_a = os.path.join(self.resources_root, "a.bin")
        file_b = os.path.join(self.resources_root, "b.bin")
        _write_file(file_a, b"111", mtime_ns=1_700_000_000_000_000_000)
        _write_file(file_b, b"222", mtime_ns=1_700_000_000_000_000_000)

        self._manifest_text(self.resources_root, hash_cache_path=self.cache_path)
        with open(self.cache_path, "r", encoding="utf-8") as fd:
            data = json.load(fd)
        self.assertEqual(set(data["entries"].keys()), {"a.bin", "b.bin"})

        os.unlink(file_b)
        self._manifest_text(self.resources_root, hash_cache_path=self.cache_path)
        with open(self.cache_path, "r", encoding="utf-8") as fd:
            data = json.load(fd)
        self.assertEqual(set(data["entries"].keys()), {"a.bin"})

    def test_corrupt_and_invalid_cache_recovers_automatically(self):
        file_a = os.path.join(self.resources_root, "a.bin")
        _write_file(file_a, b"hello", mtime_ns=1_700_000_000_000_000_000)
        expected = self._manifest_text(self.resources_root)

        # Malformed JSON
        _write_file(self.cache_path, "{not valid json")
        with mock.patch.object(
            manifest_mod, "file_md5", wraps=manifest_mod.file_md5
        ) as md5_spy:
            actual = self._manifest_text(
                self.resources_root, hash_cache_path=self.cache_path
            )
            self.assertEqual(md5_spy.call_count, 1)
        self.assertEqual(actual, expected)

        # Wrong schema version
        _write_file(self.cache_path, json.dumps({"version": 999, "entries": {}}))
        with mock.patch.object(
            manifest_mod, "file_md5", wraps=manifest_mod.file_md5
        ) as md5_spy:
            actual = self._manifest_text(
                self.resources_root, hash_cache_path=self.cache_path
            )
            self.assertEqual(md5_spy.call_count, 1)
        self.assertEqual(actual, expected)

    def test_assets_cli_manifest_with_hash_cache_outside_resources_root(self):
        _ensure_colorlog_stub()
        import assets as assets_cli

        file_a = os.path.join(self.resources_root, "apps", "Tools", "app.fap")
        _write_file(file_a, b"app-content", mtime_ns=1_700_000_000_000_000_000)

        rc = assets_cli.Main(no_exit=True)(
            [
                "manifest",
                self.resources_root,
                "--timestamp=1700000000",
                f"--hash-cache={self.cache_path}",
            ]
        )
        self.assertEqual(rc, 0)

        manifest_file = os.path.join(self.resources_root, "Manifest")
        self.assertTrue(os.path.exists(manifest_file))
        self.assertTrue(os.path.exists(self.cache_path))

        # Ensure no cache or temp files exist inside RESOURCES_ROOT
        for _, _, files in os.walk(self.resources_root):
            for name in files:
                self.assertNotIn("cache", name.lower())
                self.assertFalse(name.endswith(".tmp"))

        with open(manifest_file, "r", encoding="utf-8") as fd:
            cli_manifest = fd.read()
        self.assertEqual(cli_manifest, self._manifest_text(self.resources_root))

        # Re-run with unchanged files: file_md5 should not be called
        with mock.patch.object(
            manifest_mod, "file_md5", wraps=manifest_mod.file_md5
        ) as md5_spy:
            rc2 = assets_cli.Main(no_exit=True)(
                [
                    "manifest",
                    self.resources_root,
                    "--timestamp=1700000001",
                    f"--hash-cache={self.cache_path}",
                ]
            )
            self.assertEqual(rc2, 0)
            self.assertEqual(md5_spy.call_count, 0)


if __name__ == "__main__":
    unittest.main()
