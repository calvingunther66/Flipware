import json
import os
import shlex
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


def _ensure_oslex_stub():
    try:
        import oslex  # noqa: F401

        return
    except ImportError:
        pass

    oslex_mod = types.ModuleType("oslex")
    oslex_mod.split = shlex.split
    oslex_mod.join = shlex.join
    sys.modules["oslex"] = oslex_mod


def _ensure_scons_stubs():
    try:
        import SCons.Node.Python  # noqa: F401

        return
    except ImportError:
        pass

    scons_mod = types.ModuleType("SCons")
    action_mod = types.ModuleType("SCons.Action")
    builder_mod = types.ModuleType("SCons.Builder")
    defaults_mod = types.ModuleType("SCons.Defaults")
    errors_mod = types.ModuleType("SCons.Errors")
    node_mod = types.ModuleType("SCons.Node")
    python_node_mod = types.ModuleType("SCons.Node.Python")
    scanner_mod = types.ModuleType("SCons.Scanner")
    tool_mod = types.ModuleType("SCons.Tool")
    asm_mod = types.ModuleType("SCons.Tool.asm")
    cc_mod = types.ModuleType("SCons.Tool.cc")
    cxx_mod = types.ModuleType("SCons.Tool.cxx")

    class BuildError(Exception):
        pass

    class Action:
        def __init__(self, action, cmdstr=None):
            self.action = action
            self.cmdstr = cmdstr

        def strfunction(self, target=None, source=None, env=None):
            return env.subst(self.action, target=target, source=source)

    class Builder:
        def __init__(self, action=None, target_scanner=None, emitter=None, suffix=None):
            self.action = action
            self.target_scanner = target_scanner
            self.emitter = emitter
            self.suffix = suffix

    class ListEmitter:
        def __init__(self, emitters):
            self.emitters = emitters

    class Scanner:
        def __init__(self, function=None, node_class=None):
            self.function = function
            self.node_class = node_class

    class Value:
        def __init__(self, value, built_value=None, name=None):
            self.value = value
            self.name = name if name is not None else str(value)
            if built_value is not None:
                self.built_value = built_value

        def get_csig(self):
            return str(self.value)

    errors_mod.BuildError = BuildError
    action_mod.Action = Action
    builder_mod.Builder = Builder
    builder_mod.ListEmitter = ListEmitter
    defaults_mod.StaticObjectEmitter = object()
    defaults_mod.SharedObjectEmitter = object()
    python_node_mod.Value = Value
    node_mod.Python = python_node_mod
    scanner_mod.Scanner = Scanner
    asm_mod.ASSuffixes = [".s", ".asm"]
    asm_mod.ASPPSuffixes = [".S", ".spp"]
    cc_mod.CSuffixes = [".c"]
    cxx_mod.CXXSuffixes = [".cpp", ".cc"]
    tool_mod.asm = asm_mod
    tool_mod.cc = cc_mod
    tool_mod.cxx = cxx_mod
    tool_mod.createObjBuilders = lambda env: (
        types.SimpleNamespace(emitter={}),
        types.SimpleNamespace(emitter={}),
    )

    scons_mod.Action = action_mod
    scons_mod.Builder = builder_mod
    scons_mod.Defaults = defaults_mod
    scons_mod.Errors = errors_mod
    scons_mod.Node = node_mod
    scons_mod.Scanner = scanner_mod
    scons_mod.Tool = tool_mod

    for mod_name, mod in (
        ("SCons", scons_mod),
        ("SCons.Action", action_mod),
        ("SCons.Builder", builder_mod),
        ("SCons.Defaults", defaults_mod),
        ("SCons.Errors", errors_mod),
        ("SCons.Node", node_mod),
        ("SCons.Node.Python", python_node_mod),
        ("SCons.Scanner", scanner_mod),
        ("SCons.Tool", tool_mod),
        ("SCons.Tool.asm", asm_mod),
        ("SCons.Tool.cc", cc_mod),
        ("SCons.Tool.cxx", cxx_mod),
    ):
        sys.modules[mod_name] = mod


_ensure_oslex_stub()
_ensure_scons_stubs()

from fbt_tools import compilation_db  # noqa: E402


class _FakeFileNode:
    def __init__(self, path, abspath=None, src_node=None, exists_flag=False):
        self.path = path
        self.abspath = abspath if abspath is not None else os.path.abspath(path)
        self._src_node = src_node
        self._exists_flag = exists_flag
        self.exists_calls = 0

    @property
    def dir(self):
        return os.path.dirname(self.path)

    def rfile(self):
        return self

    def srcnode(self):
        return self._src_node if self._src_node is not None else self

    def exists(self):
        self.exists_calls += 1
        return self._exists_flag

    def __str__(self):
        return self.path

    def for_signature(self):
        return self.path

    def get_subst_proxy(self):
        return self


class _FakeDirNode:
    def __init__(self, abspath):
        self.abspath = abspath


class _FakeAction:
    def __init__(self, func):
        self._func = func
        self.calls = 0

    def strfunction(self, target=None, source=None, env=None):
        self.calls += 1
        return self._func(target=target, source=source, env=env)


class _FakeEnv(dict):
    def __init__(self, root_dir, tool_map=None, **kwargs):
        defaults = {
            "COMPILATIONDB_USE_ABSPATH": False,
            "COMPILATIONDB_PATH_FILTER": "",
            "COMPILATIONDB_SRCPATH_FILTER": "",
            "COMPILATIONDB_OMIT_BINARIES": [],
            "COMPILATIONDB_USE_BINARY_ABSPATH": False,
        }
        defaults.update(kwargs)
        super().__init__(defaults)
        self._root_dir = root_dir
        self._tool_map = tool_map or {}

    def Dir(self, path):
        if path == "#":
            return _FakeDirNode(self._root_dir)
        return _FakeDirNode(os.path.join(self._root_dir, path))

    def WhereIs(self, executable):
        return self._tool_map.get(executable)

    def subst(self, text, target=None, source=None):
        if text.startswith("$") and text[1:] in self:
            return str(self[text[1:]])
        return str(text)


def _make_cc_action():
    def _render(target=None, source=None, env=None):
        prefix = env.get("CC_PREFIX", "")
        cc = env.get("CC", "arm-none-eabi-gcc")
        flags = " ".join(env.get("CCFLAGS", []))
        parts = [
            p
            for p in (prefix, cc, "-o", str(target[0]), "-c", flags, str(source[0]))
            if p
        ]
        return " ".join(parts)

    return _FakeAction(_render)


def _cdb_entries():
    return getattr(compilation_db, "__COMPILATION_DB_ENTRIES")


class TestCompilationDbIncremental(unittest.TestCase):
    def setUp(self):
        self.tmpdir = tempfile.mkdtemp(prefix="flipware_cdb_test_")
        self._orig_entries = list(_cdb_entries())
        self._orig_tool_cache = dict(compilation_db._TOOL_PATH_CACHE)
        _cdb_entries().clear()
        compilation_db._TOOL_PATH_CACHE.clear()

    def tearDown(self):
        _cdb_entries()[:] = self._orig_entries
        compilation_db._TOOL_PATH_CACHE.clear()
        compilation_db._TOOL_PATH_CACHE.update(self._orig_tool_cache)
        shutil.rmtree(self.tmpdir, ignore_errors=True)

    def _add_entry(
        self, env, target_path, source_path, action, comstr="$CCCOM", src_node=None
    ):
        t_node = _FakeFileNode(
            target_path, abspath=os.path.join(self.tmpdir, target_path)
        )
        s_node = _FakeFileNode(
            source_path,
            abspath=os.path.join(self.tmpdir, source_path),
            src_node=src_node,
        )
        entry = compilation_db._CompilationDbEntry(
            target=[t_node],
            source=[s_node],
            action=action,
            comstr=comstr,
            env=env,
        )
        _cdb_entries().append(entry)
        return entry

    def test_scan_signature_stable_and_avoids_oslex_and_unmatched_entries(self):
        fw_env = _FakeEnv(
            self.tmpdir,
            tool_map={"arm-none-eabi-gcc": "/toolchain/bin/arm-none-eabi-gcc"},
            CC="arm-none-eabi-gcc",
            CCFLAGS=["-Os", "-DFW"],
            COMPILATIONDB_PATH_FILTER="*f7-firmware-C*",
            COMPILATIONDB_SRCPATH_FILTER="*.c*",
            COMPILATIONDB_USE_BINARY_ABSPATH=True,
        )
        upd_env = _FakeEnv(
            self.tmpdir,
            tool_map={"arm-none-eabi-gcc": "/toolchain/bin/arm-none-eabi-gcc"},
            CC="arm-none-eabi-gcc",
            CCFLAGS=["-Os", "-DUPDATER"],
            COMPILATIONDB_USE_BINARY_ABSPATH=True,
        )

        fw_action = _make_cc_action()
        upd_action = _make_cc_action()

        self._add_entry(fw_env, "build/f7-firmware-C/a.o", "src/a.c", fw_action)
        self._add_entry(fw_env, "build/f7-firmware-C/b.o", "src/b.c", fw_action)
        self._add_entry(fw_env, "build/f7-firmware-C/boot.o", "src/boot.s", fw_action)
        upd_entry = self._add_entry(
            upd_env, "build/f7-updater-C/u.o", "src/u.c", upd_action
        )

        cdb_node = _FakeFileNode(os.path.join(self.tmpdir, "compile_commands.json"))

        with (
            mock.patch.object(
                compilation_db,
                "split",
                side_effect=AssertionError("oslex.split should not run during scan"),
            ),
            mock.patch.object(
                compilation_db,
                "join",
                side_effect=AssertionError("oslex.join should not run during scan"),
            ),
        ):
            deps1 = compilation_db.scan_compilation_db(cdb_node, fw_env, None)
            deps2 = compilation_db.scan_compilation_db(cdb_node, fw_env, None)

        self.assertEqual(len(deps1), 1)
        self.assertEqual(deps1[0].name, f"__compilation_db_sig:{cdb_node.path}")
        self.assertEqual(deps1[0].get_csig(), deps2[0].get_csig())

        # Per-(env, comstr) caching: only 1 strfunction call per scan for both firmware C files
        self.assertEqual(fw_action.calls, 2)
        # Updater entry filtered out by path filter before exists() or strfunction()
        self.assertEqual(upd_action.calls, 0)
        self.assertEqual(upd_entry.source[0].exists_calls, 0)

    def test_write_compilation_db_suppresses_identical_rewrite_and_preserves_mtime(
        self,
    ):
        fw_env = _FakeEnv(
            self.tmpdir,
            tool_map={"arm-none-eabi-gcc": "/toolchain/bin/arm-none-eabi-gcc"},
            CC="arm-none-eabi-gcc",
            CC_PREFIX="ccache",
            CCFLAGS=["-Os", "-Wall"],
            COMPILATIONDB_OMIT_BINARIES=["ccache"],
            COMPILATIONDB_USE_BINARY_ABSPATH=True,
            COMPILATIONDB_PATH_FILTER="*f7-firmware-C*",
            COMPILATIONDB_SRCPATH_FILTER="*.c*",
        )
        action = _make_cc_action()
        real_src = _FakeFileNode(
            "applications/main.c",
            abspath=os.path.join(self.tmpdir, "applications/main.c"),
            exists_flag=True,
        )
        self._add_entry(
            fw_env,
            "build/f7-firmware-C/applications/main.o",
            "build/f7-firmware-C/applications/main.c",
            action,
            src_node=real_src,
        )

        out_path = os.path.join(self.tmpdir, "compile_commands.json")
        cdb_node = _FakeFileNode(out_path)

        # First write creates file
        compilation_db.write_compilation_db([cdb_node], [], fw_env)
        self.assertTrue(os.path.exists(out_path))

        with open(out_path, "rb") as fd:
            raw_bytes = fd.read()

        expected_entries = [
            {
                "command": "/toolchain/bin/arm-none-eabi-gcc -o build/f7-firmware-C/applications/main.o -c -Os -Wall build/f7-firmware-C/applications/main.c",
                "directory": self.tmpdir,
                "file": "applications/main.c",
                "output": "build/f7-firmware-C/applications/main.o",
            }
        ]
        expected_bytes = json.dumps(
            expected_entries, sort_keys=True, indent=4, separators=(",", ": ")
        ).encode("utf-8")
        self.assertEqual(raw_bytes, expected_bytes)

        # Set a known historical mtime
        fixed_ns = 1_700_000_000_000_000_000
        os.utime(out_path, ns=(fixed_ns, fixed_ns))

        # Second write with identical content must skip writing and preserve mtime
        compilation_db.write_compilation_db([cdb_node], [], fw_env)
        self.assertEqual(os.stat(out_path).st_mtime_ns, fixed_ns)

        # Changing a compiler flag updates file contents and mtime
        fw_env["CCFLAGS"] = ["-Og", "-DDEBUG"]
        compilation_db.write_compilation_db([cdb_node], [], fw_env)
        self.assertNotEqual(os.stat(out_path).st_mtime_ns, fixed_ns)
        with open(out_path, "r", encoding="utf-8") as fd:
            updated = json.load(fd)
        self.assertIn("-DDEBUG", updated[0]["command"])

    def test_signature_invalidates_on_source_flag_and_option_changes(self):
        fw_env = _FakeEnv(
            self.tmpdir,
            tool_map={"arm-none-eabi-gcc": "/toolchain/bin/arm-none-eabi-gcc"},
            CC="arm-none-eabi-gcc",
            CCFLAGS=["-Os", "-flto"],
            COMPILATIONDB_PATH_FILTER="*f7-firmware-C*",
            COMPILATIONDB_SRCPATH_FILTER="*.c*",
            COMPILATIONDB_USE_BINARY_ABSPATH=True,
        )
        action = _make_cc_action()
        self._add_entry(fw_env, "build/f7-firmware-C/a.o", "src/a.c", action)
        cdb_node = _FakeFileNode(os.path.join(self.tmpdir, "compile_commands.json"))

        sig_base = compilation_db.scan_compilation_db(cdb_node, fw_env, None)[
            0
        ].get_csig()

        # Adding a source file invalidates signature
        added = self._add_entry(fw_env, "build/f7-firmware-C/b.o", "src/b.c", action)
        sig_added = compilation_db.scan_compilation_db(cdb_node, fw_env, None)[
            0
        ].get_csig()
        self.assertNotEqual(sig_base, sig_added)

        # Reordering entries does not spuriously change signature
        _cdb_entries().reverse()
        sig_reordered = compilation_db.scan_compilation_db(cdb_node, fw_env, None)[
            0
        ].get_csig()
        self.assertEqual(sig_added, sig_reordered)

        # Removing the added file restores the exact baseline signature (no stale entries)
        _cdb_entries().remove(added)
        sig_removed = compilation_db.scan_compilation_db(cdb_node, fw_env, None)[
            0
        ].get_csig()
        self.assertEqual(sig_base, sig_removed)

        # Changing CCFLAGS invalidates signature
        fw_env["CCFLAGS"] = ["-Og", "-DFURI_DEBUG"]
        sig_flags = compilation_db.scan_compilation_db(cdb_node, fw_env, None)[
            0
        ].get_csig()
        self.assertNotEqual(sig_base, sig_flags)
        fw_env["CCFLAGS"] = ["-Os", "-flto"]

        # Toggling COMPILATIONDB_USE_ABSPATH invalidates signature
        fw_env["COMPILATIONDB_USE_ABSPATH"] = True
        sig_abspath = compilation_db.scan_compilation_db(cdb_node, fw_env, None)[
            0
        ].get_csig()
        self.assertNotEqual(sig_base, sig_abspath)
        fw_env["COMPILATIONDB_USE_ABSPATH"] = False

        # Toggling COMPILATIONDB_USE_BINARY_ABSPATH invalidates signature
        fw_env["COMPILATIONDB_USE_BINARY_ABSPATH"] = False
        sig_binabs = compilation_db.scan_compilation_db(cdb_node, fw_env, None)[
            0
        ].get_csig()
        self.assertNotEqual(sig_base, sig_binabs)
        fw_env["COMPILATIONDB_USE_BINARY_ABSPATH"] = True

        # Changing COMPILATIONDB_PATH_FILTER invalidates signature
        fw_env["COMPILATIONDB_PATH_FILTER"] = "*other*"
        sig_filter = compilation_db.scan_compilation_db(cdb_node, fw_env, None)[
            0
        ].get_csig()
        self.assertNotEqual(sig_base, sig_filter)

    def test_per_file_attribute_substitution_fallback(self):
        fw_env = _FakeEnv(
            self.tmpdir,
            CC="arm-none-eabi-gcc",
        )

        def _per_file_render(target=None, source=None, env=None):
            # Accesses source[0].dir, which triggers _PerFileSubstitutionNeeded on _SentinelNode
            return f"{env['CC']} -I{source[0].dir} -o {target[0]} -c {source[0]}"

        action = _FakeAction(_per_file_render)
        self._add_entry(fw_env, "build/dir1/a.o", "dir1/a.c", action)
        self._add_entry(fw_env, "build/dir2/b.o", "dir2/b.c", action)
        cdb_node = _FakeFileNode(os.path.join(self.tmpdir, "compile_commands.json"))

        sig1 = compilation_db.scan_compilation_db(cdb_node, fw_env, None)[0].get_csig()
        fw_env["CC"] = "clang"
        sig2 = compilation_db.scan_compilation_db(cdb_node, fw_env, None)[0].get_csig()
        self.assertNotEqual(sig1, sig2)

    def test_build_files_remove_always_build_and_preserve_precious_noclean(self):
        with open(os.path.join(ROOT, "firmware.scons"), "r", encoding="utf-8") as fd:
            fw_scons = fd.read()
        self.assertNotIn("AlwaysBuild(fwcdb)", fw_scons)
        self.assertIn("Precious(fwcdb)", fw_scons)
        self.assertIn("NoClean(fwcdb)", fw_scons)

        with open(
            os.path.join(ROOT, "scripts", "ufbt", "SConstruct"), "r", encoding="utf-8"
        ) as fd:
            ufbt_scons = fd.read()
        self.assertNotIn("AlwaysBuild(app_cdb)", ufbt_scons)
        self.assertIn("Precious(app_cdb)", ufbt_scons)
        self.assertIn("NoClean(app_cdb)", ufbt_scons)

        with open(
            os.path.join(ROOT, "scripts", "fbt_tools", "compilation_db.py"),
            "r",
            encoding="utf-8",
        ) as fd:
            cdb_src = fd.read()
        self.assertNotIn("changed_since_last_build_node", cdb_src)
        self.assertNotIn("AlwaysBuild", cdb_src)
        self.assertNotIn("NoCache", cdb_src)


if __name__ == "__main__":
    unittest.main()
