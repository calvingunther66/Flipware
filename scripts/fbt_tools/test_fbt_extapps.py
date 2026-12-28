"""Unit tests and parse-timing verification for scripts/fbt_tools/fbt_extapps.py."""

import os
import shutil
import sys
import tempfile
import threading
import time
import types
import unittest
from pathlib import Path
from unittest import mock

REPO_ROOT = Path(__file__).resolve().parents[2]
SCRIPTS_DIR = str(REPO_ROOT / "scripts")
if SCRIPTS_DIR not in sys.path:
    sys.path.insert(0, SCRIPTS_DIR)


def _install_test_stubs():
    """Install minimal SCons, ansi, and fastfap stubs when running outside fbt's Python."""
    try:
        import ansi.color  # noqa: F401
    except ModuleNotFoundError:
        ansi_mod = types.ModuleType("ansi")
        color_mod = types.ModuleType("ansi.color")

        class _FgStub:
            @staticmethod
            def _identity(text):
                return text

            brightyellow = staticmethod(_identity)
            brightmagenta = staticmethod(_identity)
            red = staticmethod(_identity)
            yellow = staticmethod(_identity)
            green = staticmethod(_identity)

        color_mod.fg = _FgStub()
        ansi_mod.color = color_mod
        sys.modules["ansi"] = ansi_mod
        sys.modules["ansi.color"] = color_mod

    try:
        import SCons.Warnings  # noqa: F401
    except ModuleNotFoundError:
        scons_mod = types.ModuleType("SCons")
        warnings_mod = types.ModuleType("SCons.Warnings")
        action_mod = types.ModuleType("SCons.Action")
        builder_mod = types.ModuleType("SCons.Builder")
        errors_mod = types.ModuleType("SCons.Errors")
        node_mod = types.ModuleType("SCons.Node")
        fs_mod = types.ModuleType("SCons.Node.FS")
        subst_mod = types.ModuleType("SCons.Subst")

        class LinkWarning(Warning):
            pass

        class UserError(Exception):
            pass

        class StopError(Exception):
            pass

        warnings_mod.LinkWarning = LinkWarning
        warnings_mod.warn = lambda cls, msg: None
        action_mod.Action = object
        builder_mod.Builder = object
        errors_mod.UserError = UserError
        errors_mod.StopError = StopError
        fs_mod.Entry = object
        fs_mod.File = object
        subst_mod.quote_spaces = lambda s: s

        scons_mod.Warnings = warnings_mod
        scons_mod.Action = action_mod
        scons_mod.Builder = builder_mod
        scons_mod.Errors = errors_mod
        scons_mod.Node = node_mod
        node_mod.FS = fs_mod
        scons_mod.Subst = subst_mod

        for name, mod in (
            ("SCons", scons_mod),
            ("SCons.Warnings", warnings_mod),
            ("SCons.Action", action_mod),
            ("SCons.Builder", builder_mod),
            ("SCons.Errors", errors_mod),
            ("SCons.Node", node_mod),
            ("SCons.Node.FS", fs_mod),
            ("SCons.Subst", subst_mod),
        ):
            sys.modules[name] = mod

    try:
        import fastfap  # noqa: F401
    except ModuleNotFoundError:
        fastfap_mod = types.ModuleType("fastfap")
        fastfap_mod.process_fap = None
        sys.modules["fastfap"] = fastfap_mod


_install_test_stubs()

import SCons.Warnings  # noqa: E402
from SCons.Errors import UserError  # noqa: E402
from fbt.sdk.cache import SdkCache  # noqa: E402
from fbt_tools import fbt_extapps  # noqa: E402

REAL_API_CSV = REPO_ROOT / "targets" / "f7" / "api_symbols.csv"
REAL_NFC_HEADER = (
    REPO_ROOT / "applications" / "main" / "nfc" / "api" / "nfc_app_api_table_i.h"
)


class _FakeFileNode:
    def __init__(self, path: str):
        self.path = path
        self.abspath = os.path.abspath(path)
        self.name = os.path.basename(path)

    def __repr__(self):
        return f"_FakeFileNode({self.path!r})"


class _FakeDirNode:
    def __init__(self, root: str):
        self.root = os.path.abspath(root)

    def File(self, relpath: str) -> _FakeFileNode:
        return _FakeFileNode(os.path.join(self.root, relpath))


class _FakeValueNode:
    def __init__(self, value):
        self.value = value

    def __eq__(self, other):
        return isinstance(other, _FakeValueNode) and self.value == other.value

    def __repr__(self):
        return f"_FakeValueNode({self.value!r})"


class _FakeEnv(dict):
    def __init__(self, root_dir: str, **kwargs):
        super().__init__(**kwargs)
        self._root_dir = os.path.abspath(root_dir)
        self.depends_calls: list[tuple[object, object]] = []
        self.always_build_calls: list[object] = []
        self.alias_calls: list[tuple[str, object]] = []
        self.clean_calls: list[tuple[object, object]] = []

    def Dir(self, path: str) -> _FakeDirNode:
        if path == "#":
            return _FakeDirNode(self._root_dir)
        return _FakeDirNode(os.path.join(self._root_dir, path))

    def File(self, path: str) -> _FakeFileNode:
        return _FakeFileNode(path)

    def Value(self, val) -> _FakeValueNode:
        return _FakeValueNode(val)

    def Depends(self, target, deps):
        self.depends_calls.append((target, deps))

    def AlwaysBuild(self, target):
        self.always_build_calls.append(target)

    def Alias(self, name, target):
        self.alias_calls.append((name, target))

    def Clean(self, target, files):
        self.clean_calls.append((target, files))

    def ObjDump(self, node):
        return _FakeFileNode(f"{node.path}.lst")

    def GlobRecursive(self, pattern, directory):
        return []

    def subst(self, text: str) -> str:
        if text == "$TARGET_HW":
            return str(self.get("TARGET_HW", "7"))
        return text


class TestFbtExtappsCaching(unittest.TestCase):
    def setUp(self):
        with fbt_extapps._SDK_CACHE_LOCK:
            fbt_extapps._SDK_CACHE.clear()
        with fbt_extapps._APP_API_TABLE_SYMS_LOCK:
            fbt_extapps._APP_API_TABLE_SYMS_CACHE.clear()

    def test_get_valid_names_equivalence_and_sorted_lists(self):
        sdk = SdkCache(str(REAL_API_CSV), load_version_only=False)
        expected = {e.name for e in sdk.get_functions()} | {
            e.name for e in sdk.get_variables()
        }
        actual = sdk.get_valid_names()
        self.assertEqual(actual, expected)
        self.assertGreater(len(actual), 3000)

        # Disabled entries must not appear in get_valid_names unless another enabled entry shares the name
        disabled_only = sdk.get_disabled_names() - expected
        self.assertTrue(actual.isdisjoint(disabled_only))

        # get_functions, get_variables, and get_headers must remain sorted by name
        for getter in (sdk.get_functions, sdk.get_variables, sdk.get_headers):
            names = [e.name for e in getter()]
            self.assertEqual(names, sorted(names))

    def test_sdk_cache_concurrent_threads_parse_once(self):
        num_threads = 16
        barrier = threading.Barrier(num_threads)
        results = []
        errors = []
        call_count = 0
        count_lock = threading.Lock()
        real_sdk_cache = fbt_extapps.SdkCache

        def counting_sdk_cache(*args, **kwargs):
            nonlocal call_count
            with count_lock:
                call_count += 1
            return real_sdk_cache(*args, **kwargs)

        def worker():
            try:
                barrier.wait()
                snap = fbt_extapps._get_sdk_snapshot(
                    str(REAL_API_CSV), load_version_only=False
                )
                results.append(snap)
            except BaseException as exc:  # pragma: no cover - test failure path
                errors.append(exc)

        with mock.patch.object(fbt_extapps, "SdkCache", side_effect=counting_sdk_cache):
            threads = [threading.Thread(target=worker) for _ in range(num_threads)]
            for t in threads:
                t.start()
            for t in threads:
                t.join()

        self.assertEqual(errors, [])
        self.assertEqual(call_count, 1)
        self.assertEqual(len(results), num_threads)
        first = results[0]
        self.assertIsInstance(first.valid_names, frozenset)
        self.assertIsInstance(first.disabled_names, frozenset)
        for snap in results[1:]:
            self.assertIs(snap, first)

    def test_prepare_app_metadata_reuses_full_snapshot(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            csv_path = os.path.join(tmpdir, "api_symbols.csv")
            shutil.copyfile(REAL_API_CSV, csv_path)
            meta_path = os.path.join(tmpdir, fbt_extapps._FAP_META_SECTION)

            call_count = 0
            real_sdk_cache = fbt_extapps.SdkCache

            def counting_sdk_cache(*args, **kwargs):
                nonlocal call_count
                call_count += 1
                return real_sdk_cache(*args, **kwargs)

            with (
                mock.patch.object(
                    fbt_extapps, "SdkCache", side_effect=counting_sdk_cache
                ),
                mock.patch.object(
                    fbt_extapps,
                    "assemble_manifest_data",
                    return_value=b"META",
                ) as mock_assemble,
            ):
                full_snap = fbt_extapps._get_sdk_snapshot(
                    csv_path, load_version_only=False
                )
                self.assertEqual(call_count, 1)

                env = _FakeEnv(
                    tmpdir,
                    SDK_DEFINITION=_FakeFileNode(csv_path),
                    APP=object(),
                    TARGET_HW="7",
                )
                fbt_extapps.prepare_app_metadata([_FakeFileNode(meta_path)], [], env)

                # Must reuse the cached full snapshot without re-instantiating SdkCache
                self.assertEqual(call_count, 1)
                mock_assemble.assert_called_once()
                self.assertEqual(
                    mock_assemble.call_args.kwargs["sdk_version"],
                    full_snap.version_int,
                )
                with open(meta_path, "rb") as f:
                    self.assertEqual(f.read(), b"META")

    def test_sdk_cache_invalidation_on_csv_edit(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            csv_path = os.path.join(tmpdir, "api_symbols.csv")
            with open(csv_path, "w") as f:
                f.write("entry,status,name,type,params\n")
                f.write("Version,+,1.2,,\n")
                f.write("Function,+,sym_alpha,void,\n")
                f.write("Function,-,sym_disabled,void,\n")

            snap1 = fbt_extapps._get_sdk_snapshot(csv_path, load_version_only=False)
            self.assertIn("sym_alpha", snap1.valid_names)
            self.assertNotIn("sym_beta", snap1.valid_names)
            self.assertIn("sym_disabled", snap1.disabled_names)

            # Edit file content and bump mtime
            with open(csv_path, "w") as f:
                f.write("entry,status,name,type,params\n")
                f.write("Version,+,1.3,,\n")
                f.write("Function,+,sym_alpha,void,\n")
                f.write("Function,+,sym_beta,void,\n")
                f.write("Function,-,sym_disabled,void,\n")
            st = os.stat(csv_path)
            os.utime(csv_path, ns=(st.st_atime_ns, st.st_mtime_ns + 1_000_000))

            snap2 = fbt_extapps._get_sdk_snapshot(csv_path, load_version_only=False)
            self.assertIsNot(snap1, snap2)
            self.assertIn("sym_beta", snap2.valid_names)
            self.assertNotEqual(snap1.version_int, snap2.version_int)

    def test_app_api_table_syms_concurrent_and_invalidation(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            header_rel = fbt_extapps._NFC_APP_API_HEADER
            header_abs = os.path.join(tmpdir, header_rel)
            os.makedirs(os.path.dirname(header_abs), exist_ok=True)
            with open(header_abs, "w") as f:
                f.write(
                    "API_METHOD(nfc_custom_fn, void, (void))\n"
                    "API_VARIABLE(I_Custom_Icon, const Icon)\n"
                )

            env = _FakeEnv(tmpdir)
            num_threads = 12
            barrier = threading.Barrier(num_threads)
            results = []
            read_count = 0
            read_lock = threading.Lock()
            real_open = open

            def counting_open(path, *args, **kwargs):
                nonlocal read_count
                if os.path.abspath(path) == os.path.abspath(header_abs):
                    with read_lock:
                        read_count += 1
                return real_open(path, *args, **kwargs)

            def worker():
                barrier.wait()
                results.append(fbt_extapps._app_api_table_syms(env, header_rel))

            with mock.patch("builtins.open", side_effect=counting_open):
                threads = [threading.Thread(target=worker) for _ in range(num_threads)]
                for t in threads:
                    t.start()
                for t in threads:
                    t.join()

            self.assertEqual(read_count, 1)
            for res in results:
                self.assertEqual(res, ("nfc_custom_fn", "I_Custom_Icon"))

            # Edit header and ensure cache invalidates
            with open(header_abs, "w") as f:
                f.write(
                    "API_METHOD(nfc_custom_fn, void, (void))\n"
                    "API_METHOD(nfc_added_fn, int, (int))\n"
                    "API_VARIABLE(I_Custom_Icon, const Icon)\n"
                )
            st = os.stat(header_abs)
            os.utime(header_abs, ns=(st.st_atime_ns, st.st_mtime_ns + 1_000_000))

            updated = fbt_extapps._app_api_table_syms(env, header_rel)
            self.assertEqual(
                updated, ("nfc_custom_fn", "nfc_added_fn", "I_Custom_Icon")
            )

    def test_app_api_table_syms_missing_header_ufbt_fallback(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            env = _FakeEnv(tmpdir)
            self.assertEqual(
                fbt_extapps._app_api_table_syms(env, fbt_extapps._NFC_APP_API_HEADER),
                (),
            )

    def test_validate_app_imports_lazy_nfc_and_warning_unlink(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            csv_path = os.path.join(tmpdir, "api_symbols.csv")
            with open(csv_path, "w") as f:
                f.write("entry,status,name,type,params\n")
                f.write("Version,+,88.3,,\n")
                f.write("Function,+,furi_hal_delay_ms,void,uint32_t\n")
                f.write("Function,-,furi_disabled_fn,void,\n")

            header_abs = os.path.join(tmpdir, fbt_extapps._NFC_APP_API_HEADER)
            os.makedirs(os.path.dirname(header_abs), exist_ok=True)
            with open(header_abs, "w") as f:
                f.write("API_METHOD(dict_attack_reset, void, (DictAttack*))\n")

            env = _FakeEnv(
                tmpdir,
                SDK_DEFINITION=_FakeFileNode(csv_path),
                _CHECK_APP=False,
            )

            # 1. Non-NFC app: clean pass, must NOT call _app_api_table_syms, keeps target file
            impsyms_clean = os.path.join(tmpdir, "regular_app.impsyms")
            with open(impsyms_clean, "w") as f:
                f.write("furi_hal_delay_ms U\n")
            with mock.patch.object(
                fbt_extapps,
                "_app_api_table_syms",
                wraps=fbt_extapps._app_api_table_syms,
            ) as spy_nfc:
                fbt_extapps._validate_app_imports(
                    [_FakeFileNode(impsyms_clean)],
                    [_FakeFileNode("build/.extapps/regular_app.fap")],
                    env,
                )
                spy_nfc.assert_not_called()
            self.assertTrue(os.path.exists(impsyms_clean))

            # 2. metroflip troika_plugin matches metroflip before nfc: must NOT call _app_api_table_syms
            impsyms_metro = os.path.join(tmpdir, "troika_plugin.impsyms")
            with open(impsyms_metro, "w") as f:
                f.write("furi_hal_delay_ms U\nmetroflip_helper U\n")
            with mock.patch.object(
                fbt_extapps,
                "_app_api_table_syms",
                wraps=fbt_extapps._app_api_table_syms,
            ) as spy_nfc:
                fbt_extapps._validate_app_imports(
                    [_FakeFileNode(impsyms_metro)],
                    [_FakeFileNode("build/.extapps/troika_plugin.fal")],
                    env,
                )
                spy_nfc.assert_not_called()
            self.assertTrue(os.path.exists(impsyms_metro))

            # 3. NFC plugin resolves dict_attack_reset via _app_api_table_syms
            impsyms_nfc = os.path.join(tmpdir, "nfc_mifare_classic.impsyms")
            with open(impsyms_nfc, "w") as f:
                f.write("furi_hal_delay_ms U\ndict_attack_reset U\n")
            with mock.patch.object(
                fbt_extapps,
                "_app_api_table_syms",
                wraps=fbt_extapps._app_api_table_syms,
            ) as spy_nfc:
                fbt_extapps._validate_app_imports(
                    [_FakeFileNode(impsyms_nfc)],
                    [_FakeFileNode("build/.extapps/nfc_mifare_classic.fal")],
                    env,
                )
                spy_nfc.assert_called_once_with(env, fbt_extapps._NFC_APP_API_HEADER)
            self.assertTrue(os.path.exists(impsyms_nfc))

            # 4. Non-strict mode with unresolved + disabled symbol: warns and unlinks target[0].abspath
            impsyms_warn = os.path.join(tmpdir, "warn_app.impsyms")
            with open(impsyms_warn, "w") as f:
                f.write("furi_disabled_fn U\nmissing_sym U\n")
            with mock.patch.object(SCons.Warnings, "warn") as mock_warn:
                fbt_extapps._validate_app_imports(
                    [_FakeFileNode(impsyms_warn)],
                    [_FakeFileNode("build/.extapps/warn_app.fap")],
                    env,
                )
                mock_warn.assert_called_once()
                self.assertIn("furi_disabled_fn", mock_warn.call_args.args[1])
                self.assertIn("in API, but disabled", mock_warn.call_args.args[1])
            self.assertFalse(os.path.exists(impsyms_warn))

            # 5. Strict mode with unresolved symbol: raises UserError
            impsyms_strict = os.path.join(tmpdir, "strict_app.impsyms")
            with open(impsyms_strict, "w") as f:
                f.write("missing_sym U\n")
            strict_env = _FakeEnv(
                tmpdir,
                SDK_DEFINITION=_FakeFileNode(csv_path),
                _CHECK_APP=True,
            )
            with self.assertRaises(UserError):
                fbt_extapps._validate_app_imports(
                    [_FakeFileNode(impsyms_strict)],
                    [_FakeFileNode("build/.extapps/strict_app.fap")],
                    strict_env,
                )

    def _run_configure_deps(
        self, root_dir: str, compact_path: str, strict: bool, force: bool
    ):
        sdk_node = _FakeFileNode(os.path.join(root_dir, "api_symbols.csv"))
        app_env = _FakeEnv(
            root_dir,
            SDK_DEFINITION=sdk_node,
            STRICT_FAP_IMPORT_CHECK=strict,
            FORCE=force,
        )

        class _FakeApp:
            appid = "sample_app"
            fap_icon = None
            _apppath = root_dir
            _assets_dirs = []
            do_strict_import_checks = True

        app = _FakeApp()
        builder = object.__new__(fbt_extapps.AppBuilder)
        builder.app = app
        builder.app_env = app_env
        builder.app_alias = f"fap_{app.appid}"
        builder.app_work_dir = _FakeDirNode(os.path.join(root_dir, "work"))
        builder.externally_built_files = []

        artifacts = fbt_extapps.FlipperExternalAppInfo(
            app=app,
            compact=_FakeFileNode(compact_path),
            debug=_FakeFileNode(f"{compact_path}.elf"),
            validator=_FakeFileNode(f"{compact_path}.impsyms"),
        )
        builder._configure_deps_and_aliases(artifacts)
        return app_env, artifacts, sdk_node

    def test_two_libraries_of_one_module_slot_are_refused(self):
        symbols = {"a": {"nfc"}, "b": {"subghz"}, "c": {"lfrfid"}}
        main, small = {"SLOT_ORIGIN": "0x1"}, {"SLOT_ORIGIN": "0x2"}
        env = {
            "SLOT_MODULES": {"lfrfid": 1, "nfc": 2, "subghz": 3},
            "SLOT_LAYOUT": {"lfrfid": small, "nfc": main, "subghz": main},
            "SDK_DEFINITION": mock.Mock(abspath="/x/targets/f7/api_symbols.csv"),
        }
        with mock.patch.object(fbt_extapps, "_get_slot_symbols", return_value=symbols):
            fbt_extapps._check_slot_libraries({"a", "c", "other"}, "app.fap", env)
            fbt_extapps._check_slot_libraries({"a", "b"}, "app.fap", {})
            with self.assertRaisesRegex(Exception, "nfc and subghz.*SLOT_EMBED_LIBS"):
                fbt_extapps._check_slot_libraries({"a", "b"}, "app.fap", env)

    def test_configure_deps_and_aliases_explicit_deps_and_force(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            # Non-NFC app without FORCE: no AlwaysBuild, deps = [SDK_DEFINITION, Value(True)]
            env, artifacts, sdk_node = self._run_configure_deps(
                tmpdir, "build/.extapps/snake.fap", strict=True, force=False
            )
            self.assertEqual(env.always_build_calls, [])
            validator_deps = [
                deps
                for target, deps in env.depends_calls
                if target is artifacts.validator
            ]
            self.assertEqual(len(validator_deps), 1)
            self.assertEqual(validator_deps[0], [sdk_node, _FakeValueNode(True)])

            # NFC app without header on disk (uFBT): header is NOT added as a dependency
            env_ufbt, artifacts_ufbt, sdk_ufbt = self._run_configure_deps(
                tmpdir, "build/.extapps/nfc_ultralight.fal", strict=False, force=False
            )
            self.assertEqual(env_ufbt.always_build_calls, [])
            ufbt_deps = [
                deps
                for target, deps in env_ufbt.depends_calls
                if target is artifacts_ufbt.validator
            ][0]
            self.assertEqual(ufbt_deps, [sdk_ufbt, _FakeValueNode(False)])

            # Create NFC header on disk: NFC app now gets the header dependency, non-NFC still does not
            header_abs = os.path.join(tmpdir, fbt_extapps._NFC_APP_API_HEADER)
            os.makedirs(os.path.dirname(header_abs), exist_ok=True)
            with open(header_abs, "w") as f:
                f.write("API_METHOD(nfc_test, void, (void))\n")

            env_nfc, artifacts_nfc, sdk_nfc = self._run_configure_deps(
                tmpdir, "build/.extapps/nfc_ultralight.fal", strict=True, force=False
            )
            nfc_deps = [
                deps
                for target, deps in env_nfc.depends_calls
                if target is artifacts_nfc.validator
            ][0]
            self.assertEqual(len(nfc_deps), 3)
            self.assertIs(nfc_deps[0], sdk_nfc)
            self.assertEqual(nfc_deps[1], _FakeValueNode(True))
            self.assertEqual(nfc_deps[2].abspath, os.path.abspath(header_abs))

            # Non-NFC app with header on disk still omits header dependency
            env_non_nfc, artifacts_non_nfc, _ = self._run_configure_deps(
                tmpdir, "build/.extapps/snake.fap", strict=True, force=False
            )
            non_nfc_deps = [
                deps
                for target, deps in env_non_nfc.depends_calls
                if target is artifacts_non_nfc.validator
            ][0]
            self.assertEqual(len(non_nfc_deps), 2)

            # With FORCE=1, AlwaysBuild IS called on validator
            env_force, artifacts_force, _ = self._run_configure_deps(
                tmpdir, "build/.extapps/snake.fap", strict=True, force=True
            )
            self.assertEqual(env_force.always_build_calls, [artifacts_force.validator])

    def test_benchmark_220_targets_parse_speedup(self):
        target_count = 220
        csv_path = str(REAL_API_CSV)

        # Uncached baseline: instantiate SdkCache and call get_valid_names 220 times
        t0 = time.perf_counter()
        baseline_names = None
        for _ in range(target_count):
            cache = SdkCache(csv_path, load_version_only=False)
            baseline_names = cache.get_valid_names()
        uncached_elapsed = time.perf_counter() - t0

        # Cached path: 220 _get_sdk_snapshot calls (1 parse + 219 cache hits)
        with fbt_extapps._SDK_CACHE_LOCK:
            fbt_extapps._SDK_CACHE.clear()
        t1 = time.perf_counter()
        cached_snap = None
        for _ in range(target_count):
            cached_snap = fbt_extapps._get_sdk_snapshot(
                csv_path, load_version_only=False
            )
        cached_elapsed = time.perf_counter() - t1

        self.assertEqual(cached_snap.valid_names, frozenset(baseline_names))
        speedup = uncached_elapsed / max(cached_elapsed, 1e-9)
        self.assertGreater(
            speedup,
            10.0,
            f"Expected >10x speedup across {target_count} targets "
            f"(uncached={uncached_elapsed:.3f}s, cached={cached_elapsed:.3f}s)",
        )


if __name__ == "__main__":
    unittest.main()
