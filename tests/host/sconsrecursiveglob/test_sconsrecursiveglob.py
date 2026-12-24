import os
import re
import shutil
import sys
import tempfile
import types
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
SCRIPTS_DIR = os.path.join(ROOT, "scripts")
if SCRIPTS_DIR not in sys.path:
    sys.path.insert(0, SCRIPTS_DIR)


def _ensure_stubs():
    try:
        import SCons.Node.FS  # noqa: F401
    except ImportError:
        _install_scons_stubs()

    try:
        import ansi.color  # noqa: F401
    except ImportError:
        ansi_mod = types.ModuleType("ansi")
        color_mod = types.ModuleType("ansi.color")
        fg_obj = types.SimpleNamespace(boldred=lambda s: s)
        color_mod.fg = fg_obj
        ansi_mod.color = color_mod
        sys.modules["ansi"] = ansi_mod
        sys.modules["ansi.color"] = color_mod


def _install_scons_stubs():
    scons_mod = types.ModuleType("SCons")
    action_mod = types.ModuleType("SCons.Action")
    builder_mod = types.ModuleType("SCons.Builder")
    errors_mod = types.ModuleType("SCons.Errors")
    platform_mod = types.ModuleType("SCons.Platform")
    script_mod = types.ModuleType("SCons.Script")
    subst_mod = types.ModuleType("SCons.Subst")
    node_mod = types.ModuleType("SCons.Node")
    fs_mod = types.ModuleType("SCons.Node.FS")

    class Action:
        def __init__(self, action, cmdstr=None):
            self.action = action
            self.cmdstr = cmdstr

    class Builder:
        def __init__(self, action=None, emitter=None, **kwargs):
            self.action = action
            self.emitter = emitter

    class StopError(Exception):
        pass

    def _flatten(seq):
        if isinstance(seq, (list, tuple)):
            out = []
            for item in seq:
                out.extend(_flatten(item))
            return out
        return [seq]

    _magic_check = re.compile(r"[*?[]")

    def has_glob_magic(s):
        return _magic_check.search(s) is not None

    class FS:
        def __init__(self):
            self._nodes = {}

    class Base:
        def __init__(self, path, fs):
            self.path = path
            self.abspath = os.path.abspath(path)
            self.name = os.path.basename(self.abspath)
            self.fs = fs

        def srcnode(self):
            return self

        def rel_path(self, other):
            return os.path.relpath(other.abspath, self.abspath)

        def get_path(self, other=None):
            if other is None:
                return self.path
            return os.path.relpath(self.abspath, other.abspath)

        def __str__(self):
            return self.path

    class EntryProxy:
        pass

    class File(Base):
        pass

    class Dir(Base):
        def File(self, name):
            full = os.path.abspath(os.path.join(self.abspath, name))
            key = ("F", full)
            if key not in self.fs._nodes:
                self.fs._nodes[key] = File(full, self.fs)
            return self.fs._nodes[key]

        def Dir(self, name):
            full = os.path.abspath(os.path.join(self.abspath, name))
            key = ("D", full)
            if key not in self.fs._nodes:
                self.fs._nodes[key] = Dir(full, self.fs)
            return self.fs._nodes[key]

        def glob(
            self, pathname, ondisk=True, source=False, strings=False, exclude=None
        ):
            if pathname != "*":
                raise AssertionError(
                    f"Unexpected non-wildcard Dir.glob({pathname!r}) call"
                )
            try:
                names = sorted(
                    n for n in os.listdir(self.abspath) if not n.startswith(".")
                )
            except OSError:
                return []
            res = []
            for n in names:
                full = os.path.join(self.abspath, n)
                if os.path.isdir(full):
                    res.append(self.Dir(n))
                else:
                    res.append(self.File(n))
            return res

    action_mod.Action = Action
    builder_mod.Builder = Builder
    errors_mod.StopError = StopError
    platform_mod.platform_default = lambda: "posix"
    script_mod.Flatten = _flatten
    subst_mod.quote_spaces = lambda s: s
    fs_mod.FS = FS
    fs_mod.Base = Base
    fs_mod.Dir = Dir
    fs_mod.File = File
    fs_mod.EntryProxy = EntryProxy
    fs_mod.has_glob_magic = has_glob_magic

    node_mod.FS = fs_mod
    scons_mod.Action = action_mod
    scons_mod.Builder = builder_mod
    scons_mod.Errors = errors_mod
    scons_mod.Platform = platform_mod
    scons_mod.Script = script_mod
    scons_mod.Subst = subst_mod
    scons_mod.Node = node_mod

    sys.modules["SCons"] = scons_mod
    sys.modules["SCons.Action"] = action_mod
    sys.modules["SCons.Builder"] = builder_mod
    sys.modules["SCons.Errors"] = errors_mod
    sys.modules["SCons.Platform"] = platform_mod
    sys.modules["SCons.Script"] = script_mod
    sys.modules["SCons.Subst"] = subst_mod
    sys.modules["SCons.Node"] = node_mod
    sys.modules["SCons.Node.FS"] = fs_mod


_ensure_stubs()

import SCons.Node.FS  # noqa: E402
from fbt_tools import fbt_assets, sconsrecursiveglob  # noqa: E402


class _TestEnv(dict):
    def __init__(self, root_dir, fs, glob_log):
        super().__init__()
        self._root_dir = root_dir
        self._fs = fs
        self._glob_log = glob_log

    def Dir(self, path):
        if not isinstance(path, str):
            return path
        full = (
            path
            if os.path.isabs(path)
            else os.path.abspath(os.path.join(self._root_dir, path))
        )
        return self._make_dir(full)

    def _make_dir(self, full):
        if hasattr(self._fs, "Dir"):
            return self._fs.Dir(full)
        key = ("D", full)
        if key not in self._fs._nodes:
            self._fs._nodes[key] = SCons.Node.FS.Dir(full, self._fs)
        return self._fs._nodes[key]

    def GlobRecursive(self, pattern, node=".", exclude=None):
        if exclude is None:
            exclude = []
        return sconsrecursiveglob.GlobRecursive(self, pattern, node, exclude)

    def GatherSources(self, sources_list, node="."):
        return sconsrecursiveglob.GatherSources(self, sources_list, node)

    def Clone(self):
        cloned = _TestEnv(self._root_dir, self._fs, self._glob_log)
        cloned.update(self)
        return cloned

    def Replace(self, **kwargs):
        self.update(kwargs)

    def subst(self, text):
        result = text
        for k, v in self.items():
            result = result.replace(f"${{{k}}}", str(v))
        return result


def _touch(root, rel_path, content=""):
    full = os.path.join(root, rel_path)
    os.makedirs(os.path.dirname(full), exist_ok=True)
    with open(full, "w", encoding="utf-8") as f:
        f.write(content)
    return full


class TestSconsRecursiveGlob(unittest.TestCase):
    def setUp(self):
        self.tmpdir = tempfile.mkdtemp(prefix="scons_glob_test_")
        self.glob_calls = []
        self._orig_glob = SCons.Node.FS.Dir.glob
        glob_calls = self.glob_calls
        orig_glob = self._orig_glob

        def _counting_glob(dir_node, pathname, *args, **kwargs):
            glob_calls.append((dir_node.abspath, pathname))
            return orig_glob(dir_node, pathname, *args, **kwargs)

        SCons.Node.FS.Dir.glob = _counting_glob

        if hasattr(SCons.Node.FS.FS, "__init__"):
            try:
                self.fs = SCons.Node.FS.FS(path=self.tmpdir)
            except TypeError:
                self.fs = SCons.Node.FS.FS()
        else:
            self.fs = SCons.Node.FS.FS()

        self.env = _TestEnv(self.tmpdir, self.fs, self.glob_calls)

    def tearDown(self):
        SCons.Node.FS.Dir.glob = self._orig_glob
        shutil.rmtree(self.tmpdir, ignore_errors=True)

    def _rel_set(self, nodes, base=None):
        base_abs = os.path.abspath(base or self.tmpdir)
        return sorted(
            os.path.relpath(n.abspath, base_abs).replace("\\", "/") for n in nodes
        )

    def test_single_pattern_and_default_backup_exclusion(self):
        _touch(self.tmpdir, "main.c")
        _touch(self.tmpdir, "main.c~")
        _touch(self.tmpdir, "sub/helper.c")
        _touch(self.tmpdir, "sub/helper.h")

        res = self.env.GlobRecursive("*.c", self.env.Dir(self.tmpdir))
        self.assertEqual(self._rel_set(res), ["main.c", "sub/helper.c"])
        # At most 1 node.glob call per unique directory (root and sub)
        self.assertEqual(len(self.glob_calls), 2)
        self.assertEqual(len({d for d, _ in self.glob_calls}), 2)

        # Repeated call with another pattern reuses cache: 0 new node.glob calls
        res_h = self.env.GlobRecursive("*.h", self.env.Dir(self.tmpdir))
        self.assertEqual(self._rel_set(res_h), ["sub/helper.h"])
        self.assertEqual(len(self.glob_calls), 2)

    def test_pattern_sequence_and_mixed_literal_deduplication(self):
        _touch(self.tmpdir, "app.c")
        _touch(self.tmpdir, "app.cpp")
        _touch(self.tmpdir, "sub/mod.c")
        _touch(self.tmpdir, "sub/mod.cpp")
        _touch(self.tmpdir, "extra.S")

        res = self.env.GlobRecursive(
            ["*.c", "*.cpp", "extra.S", "app.c"],
            self.env.Dir(self.tmpdir),
        )
        self.assertEqual(
            self._rel_set(res),
            ["app.c", "app.cpp", "extra.S", "sub/mod.c", "sub/mod.cpp"],
        )
        # No duplicate nodes even when literal overlaps with glob
        self.assertEqual(len(res), 5)
        self.assertEqual(len(self.glob_calls), 2)

    def test_literal_file_path_makes_no_glob_calls(self):
        _touch(self.tmpdir, "sub/only.c")
        res = self.env.GlobRecursive("sub/only.c", self.env.Dir(self.tmpdir))
        self.assertEqual(self._rel_set(res), ["sub/only.c"])
        self.assertEqual(len(self.glob_calls), 0)

    def test_star_pattern_returns_cached_children(self):
        _touch(self.tmpdir, "a.txt")
        _touch(self.tmpdir, "b.txt~")
        _touch(self.tmpdir, "nested/c.txt")

        res = self.env.GlobRecursive("*", self.env.Dir(self.tmpdir))
        self.assertEqual(self._rel_set(res), ["a.txt", "nested", "nested/c.txt"])
        self.assertEqual(len(self.glob_calls), 2)

        # Second "*" call from a cloned env hits the shared FS cache
        cloned = self.env.Clone()
        res2 = cloned.GlobRecursive("*", cloned.Dir(self.tmpdir))
        self.assertEqual(self._rel_set(res2), ["a.txt", "nested", "nested/c.txt"])
        self.assertEqual(len(self.glob_calls), 2)

    def test_nested_multi_segment_patterns(self):
        _touch(self.tmpdir, "frame_rate")  # depth 1: must NOT match **/frame_rate
        _touch(self.tmpdir, "Common/Loading/frame_rate")
        _touch(self.tmpdir, "MainMenu/NFC/frame_rate")
        _touch(self.tmpdir, "src/core.c")
        _touch(self.tmpdir, "src/sub/deep.cpp")

        fr = self.env.GlobRecursive("**/frame_rate", self.env.Dir(self.tmpdir))
        self.assertEqual(
            self._rel_set(fr),
            ["Common/Loading/frame_rate", "MainMenu/NFC/frame_rate"],
        )
        # Every visited directory called node.glob at most once
        self.assertEqual(len(self.glob_calls), len({d for d, _ in self.glob_calls}))

        before = len(self.glob_calls)
        src = self.env.GlobRecursive(
            ["src/*.c", "src/*/*.c*"], self.env.Dir(self.tmpdir)
        )
        self.assertEqual(self._rel_set(src), ["src/core.c", "src/sub/deep.cpp"])
        # Zero additional node.glob calls because directories are already cached
        self.assertEqual(len(self.glob_calls), before)

    def test_gather_sources_exclusions_and_directory_pruning(self):
        _touch(self.tmpdir, "app.c")
        _touch(self.tmpdir, "app.cpp")
        _touch(self.tmpdir, "ignored_extra_scenes.c")
        _touch(self.tmpdir, "lib/private.c")
        _touch(self.tmpdir, "lib/deep/nested.c")
        _touch(self.tmpdir, "assets/data.c")
        _touch(self.tmpdir, "hf_interface_fal/hf.c")
        _touch(self.tmpdir, "other_fal/ok.c")

        res = self.env.GatherSources(
            [
                "*.c",
                "*.cpp",
                "!lib",
                "!./assets",
                "!*_extra_scenes.c",
            ],
            self.env.Dir(self.tmpdir),
        )
        self.assertEqual(
            self._rel_set(res),
            ["app.c", "app.cpp", "hf_interface_fal/hf.c", "other_fal/ok.c"],
        )
        # Excluded directories (lib, lib/deep, assets) must NOT be descended into
        visited_rel = {
            os.path.relpath(d, self.tmpdir).replace("\\", "/")
            for d, _ in self.glob_calls
        }
        self.assertNotIn("lib", visited_rel)
        self.assertNotIn("lib/deep", visited_rel)
        self.assertNotIn("assets", visited_rel)
        # At most 1 node.glob per visited directory
        self.assertEqual(len(self.glob_calls), len(visited_rel))

        # Multi-segment exclusion pattern
        res_multi = self.env.GatherSources(
            ["*/*.c", "!hf_interface_fal/*.c", "!lib", "!./assets"],
            self.env.Dir(self.tmpdir),
        )
        self.assertEqual(self._rel_set(res_multi), ["other_fal/ok.c"])

    def test_icons_emitter_single_pass_and_shared_cache(self):
        icons_root = os.path.join(self.tmpdir, "assets/icons")
        _touch(icons_root, "Common/icon_10x10.png")
        _touch(icons_root, "Common/Loader_8x8/frame_0.png")
        _touch(icons_root, "Common/Loader_8x8/frame_rate")
        _touch(icons_root, "frame_rate")  # depth 1, ignored by **/frame_rate
        _touch(icons_root, "Common/notes.txt")
        _touch(icons_root, "Common/backup.png~")

        icon_dir = self.env.Dir(icons_root)
        out1 = self.env.Dir(os.path.join(self.tmpdir, "build/icons"))
        out2 = self.env.Dir(os.path.join(self.tmpdir, "build/compiled"))

        env1 = self.env.Clone()
        env1.Replace(ICON_SRC_DIR=icon_dir, ICON_FILE_NAME="assets_icons")
        t1, s1 = fbt_assets._icons_emitter([out1], [], env1)

        self.assertEqual(
            [os.path.basename(n.abspath) for n in t1],
            ["assets_icons.c", "assets_icons.h"],
        )
        self.assertEqual(
            self._rel_set(s1, icons_root),
            [
                "Common/Loader_8x8/frame_0.png",
                "Common/Loader_8x8/frame_rate",
                "Common/icon_10x10.png",
            ],
        )
        # 3 unique dirs: icons_root, Common, Common/Loader_8x8
        self.assertEqual(len(self.glob_calls), 3)

        # Second CompileIcons call (dropin_icons) reuses cached listings: 0 new globs
        env2 = self.env.Clone()
        env2.Replace(ICON_SRC_DIR=icon_dir, ICON_FILE_NAME="_assets_icons_dropin")
        t2, s2 = fbt_assets._icons_emitter([out2], [], env2)
        self.assertEqual(self._rel_set(s2, icons_root), self._rel_set(s1, icons_root))
        self.assertEqual(len(self.glob_calls), 3)

    def test_packs_emitter_single_pass_classification(self):
        packs_root = os.path.join(self.tmpdir, "assets/packs")
        _touch(packs_root, "PackA/Anims/manifest.txt")
        _touch(packs_root, "PackA/Anims/Anim1/frame_0.png")
        _touch(packs_root, "PackA/Anims/Anim1/frame_1.bm")
        _touch(packs_root, "PackA/Anims/Anim1/meta.txt")
        _touch(packs_root, "PackA/Icons/Main/AnimIcon/frame_0.png")
        _touch(packs_root, "PackA/Icons/Main/AnimIcon/frame_1.bm")
        _touch(packs_root, "PackA/Icons/Main/AnimIcon/frame_rate")
        _touch(packs_root, "PackA/Icons/Main/AnimIcon2/meta")
        _touch(packs_root, "PackA/Icons/SubGhz/static.png")
        _touch(packs_root, "PackA/Icons/SubGhz/ready.bmx")
        _touch(packs_root, "PackA/Fonts/Primary.c")
        _touch(packs_root, "PackA/Fonts/Secondary.u8f")
        _touch(packs_root, "PackA/Fonts/backup.c~")

        src_dir = self.env.Dir(packs_root)
        out_dir = self.env.Dir(os.path.join(self.tmpdir, "build/packs"))

        targets, _ = fbt_assets._packs_emitter([out_dir], [src_dir], self.env)
        expected = sorted(
            [
                "PackA/Anims/manifest.txt",
                "PackA/Anims/Anim1/frame_0.bm",
                "PackA/Anims/Anim1/frame_1.bm",
                "PackA/Icons/Main/AnimIcon/frame_0.bm",
                "PackA/Icons/Main/AnimIcon/frame_1.bm",
                "PackA/Icons/Main/AnimIcon/meta",
                "PackA/Icons/Main/AnimIcon2/meta",
                "PackA/Icons/SubGhz/static.bmx",
                "PackA/Icons/SubGhz/ready.bmx",
                "PackA/Fonts/Primary.u8f",
                "PackA/Fonts/Secondary.u8f",
            ]
        )
        self.assertEqual(self._rel_set(targets, out_dir.abspath), expected)
        # Exactly 1 node.glob call per unique directory in assets/packs
        unique_dirs = {d for d, _ in self.glob_calls}
        self.assertEqual(len(self.glob_calls), len(unique_dirs))
        self.assertEqual(len(unique_dirs), 10)


if __name__ == "__main__":
    unittest.main()
