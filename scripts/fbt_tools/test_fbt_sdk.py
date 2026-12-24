"""Unit tests and benchmark verification for scripts/fbt_tools/fbt_sdk.py."""

import json
import os
import shutil
import statistics
import sys
import tempfile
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
    """Install minimal ansi, SCons, and fbt.sdk.collector stubs when running outside fbt's Python."""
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
        import SCons.Util  # noqa: F401
    except ModuleNotFoundError:
        scons_mod = types.ModuleType("SCons")
        action_mod = types.ModuleType("SCons.Action")
        builder_mod = types.ModuleType("SCons.Builder")
        errors_mod = types.ModuleType("SCons.Errors")
        platform_mod = types.ModuleType("SCons.Platform")
        script_mod = types.ModuleType("SCons.Script")
        subst_mod = types.ModuleType("SCons.Subst")
        util_mod = types.ModuleType("SCons.Util")

        class UserError(Exception):
            pass

        class StopError(Exception):
            pass

        class _EntryStub:
            def __init__(self, path):
                self.path = str(path)

            def __str__(self):
                return self.path

        class _LogicalLinesStub:
            def __init__(self, fileobj):
                self._fileobj = fileobj

            def readlines(self):
                lines = []
                buf = ""
                for raw in self._fileobj:
                    stripped = raw.rstrip("\r\n")
                    if stripped.endswith("\\"):
                        buf += stripped[:-1]
                    else:
                        lines.append(buf + stripped)
                        buf = ""
                if buf:
                    lines.append(buf)
                return lines

        action_mod.Action = object
        builder_mod.Builder = object
        errors_mod.UserError = UserError
        errors_mod.StopError = StopError
        platform_mod.platform_default = lambda: "posix"
        script_mod.Entry = _EntryStub
        subst_mod.quote_spaces = lambda s: s
        util_mod.LogicalLines = _LogicalLinesStub

        scons_mod.Action = action_mod
        scons_mod.Builder = builder_mod
        scons_mod.Errors = errors_mod
        scons_mod.Platform = platform_mod
        scons_mod.Script = script_mod
        scons_mod.Subst = subst_mod
        scons_mod.Util = util_mod

        for name, mod in (
            ("SCons", scons_mod),
            ("SCons.Action", action_mod),
            ("SCons.Builder", builder_mod),
            ("SCons.Errors", errors_mod),
            ("SCons.Platform", platform_mod),
            ("SCons.Script", script_mod),
            ("SCons.Subst", subst_mod),
            ("SCons.Util", util_mod),
        ):
            sys.modules[name] = mod

    try:
        import fbt.sdk.collector  # noqa: F401
    except ModuleNotFoundError:
        collector_mod = types.ModuleType("fbt.sdk.collector")

        class _SdkCollectorStub:
            pass

        collector_mod.SdkCollector = _SdkCollectorStub
        sys.modules["fbt.sdk.collector"] = collector_mod


_install_test_stubs()

from fbt_tools import fbt_sdk  # noqa: E402


class _FakeFileNode:
    def __init__(self, path: str):
        self.path = os.path.normpath(path)
        self.abspath = os.path.abspath(self.path)

    def Dir(self, relpath: str) -> "_FakeDirNode":
        base = os.path.dirname(self.path)
        return _FakeDirNode(os.path.normpath(os.path.join(base, relpath)))

    def __str__(self):
        return self.path


class _FakeDirNode:
    def __init__(self, path: str, relpath: str | None = None):
        self.path = os.path.normpath(path)
        self.abspath = os.path.abspath(self.path)
        self.relpath = relpath if relpath is not None else self.path

    def Dir(self, relpath: str) -> "_FakeDirNode":
        return _FakeDirNode(os.path.normpath(os.path.join(self.path, relpath)))

    def File(self, relpath: str) -> _FakeFileNode:
        return _FakeFileNode(os.path.normpath(os.path.join(self.path, relpath)))

    def __str__(self):
        return self.path


class _FakeEnv(dict):
    def __init__(self, **kwargs):
        super().__init__(**kwargs)

    def Clone(self, **kwargs) -> "_FakeEnv":
        cloned = _FakeEnv(**self)
        cloned.update(kwargs)
        return cloned

    def Replace(self, **kwargs):
        self.update(kwargs)

    def Dir(self, path: str) -> _FakeDirNode:
        return _FakeDirNode(path, relpath=os.path.normpath(path))

    def subst(self, text: str, target=None) -> str:
        result = text
        if target is not None:
            result = result.replace("${TARGET}", str(target)).replace(
                "$TARGET", str(target)
            )
        # Expand longer variable names first so $CXXFLAGS precedes $CCFLAGS, etc.
        for key in sorted(self.keys(), key=len, reverse=True):
            val = self[key]
            if isinstance(val, list):
                val_str = " ".join(str(x) for x in val)
            else:
                val_str = str(val)
            result = result.replace(f"${{{key}}}", val_str)
            result = result.replace(f"${key}", val_str)
        return result


class _SdkTreeTestBase(unittest.TestCase):
    def setUp(self):
        self._orig_cwd = os.getcwd()
        self._tmpdir = tempfile.TemporaryDirectory()
        self.root = self._tmpdir.name
        os.chdir(self.root)

    def tearDown(self):
        os.chdir(self._orig_cwd)
        self._tmpdir.cleanup()

    def _write_file(self, relpath: str, content: str) -> str:
        full_path = os.path.join(self.root, relpath)
        os.makedirs(os.path.dirname(full_path), exist_ok=True)
        with open(full_path, "wt") as f:
            f.write(content)
        return full_path

    def _write_deps(self, deps_relpath: str, headers: list[str]) -> _FakeFileNode:
        deps_path = self._write_file(
            deps_relpath,
            "sdk_origin.i: sdk_origin.c " + " \\\n  ".join(headers) + "\n",
        )
        return _FakeFileNode(os.path.relpath(deps_path, self.root))

    def _make_env(
        self,
        *,
        target_hw: str = "7",
        ccflags: str = "-Wall -O2",
        cxxflags: str = "-std=c++20",
        cpppath: list[str] | None = None,
        linker_script: str = "targets/f7/f7_linker.ld",
        sdk_def: str = "targets/f7/api_symbols.csv",
    ) -> _FakeEnv:
        return _FakeEnv(
            TARGET_HW=target_hw,
            CCFLAGS=ccflags,
            _CCCOMCOM="-I${CPPPATH}",
            CXXFLAGS=cxxflags,
            LINKFLAGS="-T${LINKER_SCRIPT_PATH} -Wl,-Map=${TARGET}.map",
            LIBS="m c",
            CPPPATH=cpppath if cpppath is not None else ["furi", "lib/sub"],
            LINKER_SCRIPT_PATH=linker_script,
            SDK_DEFINITION=_FakeFileNode(sdk_def),
        )

    def _run_deploy(
        self,
        env: _FakeEnv,
        deps_node: _FakeFileNode,
        sdk_root_rel: str = "build/sdk_headers",
    ) -> _FakeFileNode:
        target_opts = _FakeFileNode(os.path.join(sdk_root_rel, "sdk.opts"))
        builder = fbt_sdk.SdkTreeBuilder(env, [target_opts], [deps_node])
        builder.deploy_action()
        return target_opts


class TestFbtSdkIncrementalSync(_SdkTreeTestBase):
    def _create_base_sources(self):
        self._write_file(
            "furi/core/kernel.h", "#pragma once\nvoid kernel_init(void);\n"
        )
        self._write_file("furi/core/log.hpp", "#pragma once\nvoid log_msg();\n")
        self._write_file("lib/sub/helper.h", "#pragma once\nint helper(void);\n")
        self._write_file("targets/f7/f7_linker.ld", "SECTIONS {}\n")
        self._write_file("targets/f7/api_symbols.csv", "Version,+,1.0,,\n")

    def test_clean_build_creates_tree_and_sdk_opts(self):
        self._create_base_sources()
        deps = self._write_deps(
            "build/sdk_origin.d",
            ["furi/core/kernel.h", "furi/core/log.hpp", "lib/sub/helper.h"],
        )
        env = self._make_env()

        # sdk_root_dir does not exist yet
        self.assertFalse(os.path.exists("build/sdk_headers"))
        target_opts = self._run_deploy(env, deps)

        self.assertTrue(os.path.isfile(target_opts.path))
        self.assertTrue(os.path.isfile("build/sdk_headers/f7_sdk/furi/core/kernel.h"))
        self.assertTrue(os.path.isfile("build/sdk_headers/f7_sdk/furi/core/log.hpp"))
        self.assertTrue(os.path.isfile("build/sdk_headers/f7_sdk/lib/sub/helper.h"))
        self.assertTrue(
            os.path.isfile("build/sdk_headers/f7_sdk/targets/f7/f7_linker.ld")
        )
        self.assertTrue(
            os.path.isfile("build/sdk_headers/f7_sdk/targets/f7/api_symbols.csv")
        )

        with open(target_opts.path, "rt") as f:
            meta = json.load(f)
        self.assertEqual(meta["hardware"], "7")
        self.assertEqual(
            meta["sdk_symbols"], "SDK_ROOT_DIR/f7_sdk/targets/f7/api_symbols.csv"
        )
        self.assertEqual(meta["sdk_path_subst"], "SDK_ROOT_DIR")
        self.assertEqual(meta["app_ep_subst"], "SDK_APP_EP_SUBST")
        self.assertEqual(meta["map_file_subst"], "SDK_MAP_FILE_SUBST")

    def test_noop_rerun_preserves_mtimes_inodes_and_skips_copies(self):
        self._create_base_sources()
        headers = ["furi/core/kernel.h", "furi/core/log.hpp", "lib/sub/helper.h"]
        deps = self._write_deps("build/sdk_origin.d", headers)
        env = self._make_env()

        target_opts = self._run_deploy(env, deps)

        # Backdate sdk.opts so any rewrite would observably change its mtime
        opts_before = os.stat(target_opts.path)
        backdated_ns = opts_before.st_mtime_ns - 5_000_000_000
        os.utime(target_opts.path, ns=(opts_before.st_atime_ns, backdated_ns))
        opts_before = os.stat(target_opts.path)

        deployed_files = [
            "build/sdk_headers/f7_sdk/furi/core/kernel.h",
            "build/sdk_headers/f7_sdk/furi/core/log.hpp",
            "build/sdk_headers/f7_sdk/lib/sub/helper.h",
            "build/sdk_headers/f7_sdk/targets/f7/f7_linker.ld",
            "build/sdk_headers/f7_sdk/targets/f7/api_symbols.csv",
        ]
        stats_before = {p: os.lstat(p) for p in deployed_files}

        with mock.patch.object(fbt_sdk.shutil, "copy2", wraps=shutil.copy2) as spy_copy:
            self._run_deploy(env, deps)
            spy_copy.assert_not_called()

        for p, before in stats_before.items():
            after = os.lstat(p)
            self.assertEqual(after.st_ino, before.st_ino, f"inode changed for {p}")
            self.assertEqual(
                after.st_mtime_ns, before.st_mtime_ns, f"mtime changed for {p}"
            )

        opts_after = os.stat(target_opts.path)
        self.assertEqual(opts_after.st_ino, opts_before.st_ino)
        self.assertEqual(opts_after.st_mtime_ns, opts_before.st_mtime_ns)

    def test_single_header_update_copies_only_changed_file(self):
        self._create_base_sources()
        headers = ["furi/core/kernel.h", "furi/core/log.hpp", "lib/sub/helper.h"]
        deps = self._write_deps("build/sdk_origin.d", headers)
        env = self._make_env()

        target_opts = self._run_deploy(env, deps)
        opts_before = os.stat(target_opts.path)
        os.utime(
            target_opts.path,
            ns=(opts_before.st_atime_ns, opts_before.st_mtime_ns - 5_000_000_000),
        )
        opts_before = os.stat(target_opts.path)

        unchanged_dst = "build/sdk_headers/f7_sdk/furi/core/log.hpp"
        changed_dst = "build/sdk_headers/f7_sdk/furi/core/kernel.h"
        unchanged_before = os.lstat(unchanged_dst)

        # Modify kernel.h and ensure mtime advances
        self._write_file(
            "furi/core/kernel.h",
            "#pragma once\nvoid kernel_init(void);\nvoid kernel_tick(void);\n",
        )
        src_stat = os.stat("furi/core/kernel.h")
        os.utime(
            "furi/core/kernel.h",
            ns=(src_stat.st_atime_ns, src_stat.st_mtime_ns + 2_000_000_000),
        )

        with mock.patch.object(fbt_sdk.shutil, "copy2", wraps=shutil.copy2) as spy_copy:
            self._run_deploy(env, deps)
            self.assertEqual(spy_copy.call_count, 1)
            self.assertTrue(
                spy_copy.call_args.args[0].endswith(
                    os.path.join("furi", "core", "kernel.h")
                )
            )

        with open(changed_dst, "rt") as f:
            self.assertIn("kernel_tick", f.read())

        unchanged_after = os.lstat(unchanged_dst)
        self.assertEqual(unchanged_after.st_ino, unchanged_before.st_ino)
        self.assertEqual(unchanged_after.st_mtime_ns, unchanged_before.st_mtime_ns)

        opts_after = os.stat(target_opts.path)
        self.assertEqual(opts_after.st_mtime_ns, opts_before.st_mtime_ns)

    def test_stale_files_empty_dirs_and_other_target_hw_pruned(self):
        self._create_base_sources()
        self._write_file("lib/old/legacy.h", "#pragma once\n")
        deps1 = self._write_deps(
            "build/sdk_origin.d",
            [
                "furi/core/kernel.h",
                "furi/core/log.hpp",
                "lib/sub/helper.h",
                "lib/old/legacy.h",
            ],
        )
        env = self._make_env(target_hw="7")
        target_opts = self._run_deploy(env, deps1)

        # Plant stale sibling TARGET_HW directory and stray root file
        self._write_file(
            "build/sdk_headers/f18_sdk/furi/core/kernel.h", "#pragma once\n"
        )
        self._write_file("build/sdk_headers/stray.txt", "stale\n")

        # Backdate sdk.opts to verify preservation during pruning
        opts_before = os.stat(target_opts.path)
        os.utime(
            target_opts.path,
            ns=(opts_before.st_atime_ns, opts_before.st_mtime_ns - 5_000_000_000),
        )
        opts_before = os.stat(target_opts.path)

        # Remove lib/old/legacy.h from deps
        deps2 = self._write_deps(
            "build/sdk_origin.d",
            ["furi/core/kernel.h", "furi/core/log.hpp", "lib/sub/helper.h"],
        )
        self._run_deploy(env, deps2)

        self.assertFalse(os.path.exists("build/sdk_headers/f7_sdk/lib/old/legacy.h"))
        self.assertFalse(os.path.exists("build/sdk_headers/f7_sdk/lib/old"))
        self.assertFalse(os.path.exists("build/sdk_headers/f18_sdk"))
        self.assertFalse(os.path.exists("build/sdk_headers/stray.txt"))
        self.assertTrue(os.path.isfile("build/sdk_headers/f7_sdk/lib/sub/helper.h"))

        opts_after = os.stat(target_opts.path)
        self.assertEqual(opts_after.st_mtime_ns, opts_before.st_mtime_ns)

    def test_symlink_replacement_for_header_dir_and_sdk_opts(self):
        self._create_base_sources()
        deps = self._write_deps(
            "build/sdk_origin.d",
            ["furi/core/kernel.h", "lib/sub/helper.h"],
        )
        env = self._make_env()

        outside_file = self._write_file("outside/target.h", "ORIGINAL OUTSIDE\n")
        outside_opts = self._write_file("outside/opts.json", '{"keep": true}')
        outside_dir = os.path.join(self.root, "outside", "dir_target")
        os.makedirs(outside_dir, exist_ok=True)

        # Prepare sdk_headers with symlinks at header path, directory path, and sdk.opts
        os.makedirs("build/sdk_headers/f7_sdk/furi/core", exist_ok=True)
        os.makedirs("build/sdk_headers/f7_sdk/lib", exist_ok=True)
        os.symlink(outside_file, "build/sdk_headers/f7_sdk/furi/core/kernel.h")
        os.symlink(outside_dir, "build/sdk_headers/f7_sdk/lib/sub")
        os.symlink(outside_opts, "build/sdk_headers/sdk.opts")

        target_opts = self._run_deploy(env, deps)

        # All deployed destinations must be regular files/dirs, not symlinks
        dst_header = "build/sdk_headers/f7_sdk/furi/core/kernel.h"
        dst_dir = "build/sdk_headers/f7_sdk/lib/sub"
        self.assertFalse(os.path.islink(dst_header))
        self.assertTrue(os.path.isfile(dst_header))
        self.assertFalse(os.path.islink(dst_dir))
        self.assertTrue(os.path.isdir(dst_dir))
        self.assertFalse(os.path.islink(target_opts.path))
        self.assertTrue(os.path.isfile(target_opts.path))

        # External targets must remain untouched
        with open(outside_file, "rt") as f:
            self.assertEqual(f.read(), "ORIGINAL OUTSIDE\n")
        with open(outside_opts, "rt") as f:
            self.assertEqual(f.read(), '{"keep": true}')
        self.assertEqual(os.listdir(outside_dir), [])

    def test_sdk_meta_save_to_rewrites_only_on_content_change(self):
        self._create_base_sources()
        deps = self._write_deps("build/sdk_origin.d", ["furi/core/kernel.h"])
        env1 = self._make_env(ccflags="-Wall -O2")

        target_opts = self._run_deploy(env1, deps)
        with open(target_opts.path, "rt") as f:
            meta1 = json.load(f)
        self.assertIn("-O2", meta1["cc_args"])

        # Backdate sdk.opts and rerun with changed CCFLAGS -> must rewrite
        opts_before = os.stat(target_opts.path)
        os.utime(
            target_opts.path,
            ns=(opts_before.st_atime_ns, opts_before.st_mtime_ns - 5_000_000_000),
        )
        opts_before = os.stat(target_opts.path)

        env2 = self._make_env(ccflags="-Wall -Os")
        self._run_deploy(env2, deps)

        opts_after = os.stat(target_opts.path)
        self.assertGreater(opts_after.st_mtime_ns, opts_before.st_mtime_ns)
        with open(target_opts.path, "rt") as f:
            meta2 = json.load(f)
        self.assertIn("-Os", meta2["cc_args"])

    def test_benchmark_incremental_vs_full_wipe_representative_tree(self):
        # Representative tree matching Flipware SDK (~650 files across ~120 dirs, ~2.7 MiB)
        num_dirs = 120
        files_per_dir = 5
        payload = "/* sdk header */\n" + ("extern int api_sym(int x);\n" * 160)

        headers = []
        for d in range(num_dirs):
            for f_idx in range(files_per_dir):
                rel = f"sdk_src/mod_{d // 10}/sub_{d}/hdr_{f_idx}.h"
                self._write_file(rel, payload)
                headers.append(rel)

        self._write_file("targets/f7/f7_linker.ld", "SECTIONS {}\n")
        self._write_file("targets/f7/api_symbols.csv", "Version,+,1.0,,\n")
        deps = self._write_deps("build/sdk_origin.d", headers)
        env = self._make_env(cpppath=["sdk_src"])

        # Initial clean deploy
        self._run_deploy(env, deps)

        target_opts = _FakeFileNode("build/sdk_headers/sdk.opts")
        builder = fbt_sdk.SdkTreeBuilder(env, [target_opts], [deps])
        builder._parse_sdk_depends()

        def full_wipe_deploy():
            dirs_to_create = {
                builder.sdk_deploy_dir.Dir(dirpath).path
                for dirpath in builder.header_dirs
            }
            shutil.rmtree(builder.sdk_root_dir.path, ignore_errors=False)
            for sdkdir in dirs_to_create:
                os.makedirs(sdkdir, exist_ok=True)
            for header in builder.header_depends:
                shutil.copy2(header, builder.sdk_deploy_dir.File(header).path)

        runs = 5
        full_times_ms = []
        for _ in range(runs):
            t0 = time.perf_counter()
            full_wipe_deploy()
            full_times_ms.append((time.perf_counter() - t0) * 1000.0)

        # Ensure sdk.opts exists before incremental runs
        builder._generate_sdk_meta()

        noop_times_ms = []
        for _ in range(runs):
            t0 = time.perf_counter()
            builder._run_deploy_commands()
            noop_times_ms.append((time.perf_counter() - t0) * 1000.0)

        one_changed_times_ms = []
        changed_header = headers[0]
        for i in range(runs):
            self._write_file(changed_header, payload + f"// edit {i}\n")
            st = os.stat(changed_header)
            os.utime(
                changed_header,
                ns=(st.st_atime_ns, st.st_mtime_ns + (i + 1) * 1_000_000),
            )
            t0 = time.perf_counter()
            builder._run_deploy_commands()
            one_changed_times_ms.append((time.perf_counter() - t0) * 1000.0)

        full_median = statistics.median(full_times_ms)
        noop_median = statistics.median(noop_times_ms)
        one_changed_median = statistics.median(one_changed_times_ms)

        self.assertLess(
            noop_median,
            full_median * 0.5,
            f"Expected incremental no-op ({noop_median:.2f} ms) to be >2x faster "
            f"than full wipe ({full_median:.2f} ms)",
        )
        self.assertLess(
            one_changed_median,
            full_median * 0.5,
            f"Expected incremental 1-changed ({one_changed_median:.2f} ms) to be >2x faster "
            f"than full wipe ({full_median:.2f} ms)",
        )


if __name__ == "__main__":
    unittest.main()
