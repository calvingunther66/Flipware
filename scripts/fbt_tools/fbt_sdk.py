import json
import os
import pathlib
import posixpath
import shutil
import stat

from fbt.sdk.cache import SdkCache
from fbt.sdk.collector import SdkCollector
from fbt.util import PosixPathWrapper
from SCons.Action import Action
from SCons.Builder import Builder
from SCons.Errors import UserError

# from SCons.Scanner import C
from SCons.Script import Entry
from SCons.Util import LogicalLines


def ProcessSdkDepends(env, filename):
    try:
        with open(filename, "r") as fin:
            lines = LogicalLines(fin).readlines()
    except OSError:
        return []

    _, depends = lines[0].split(":", 1)
    depends = depends.split()
    depends.pop(0)  # remove the .c file
    depends = list(
        # Don't create dependency on non-existing files
        # (e.g. when they were renamed since last build)
        filter(
            lambda file: file.exists(),
            (env.File(f"#{path}") for path in depends),
        )
    )
    return depends


def _api_amalgam_emitter(target, source, env):
    target.append(env.ChangeFileExtension(target[0], ".d"))
    target.append(env.ChangeFileExtension(target[0], ".i.c"))
    return target, source


def _api_amalgam_gen_origin_header(target, source, env):
    mega_file = env.subst("${TARGET}.c", target=target[0])
    with open(mega_file, "wt") as sdk_c:
        sdk_c.write(
            "\n".join(f"#include <{h.srcnode().path}>" for h in env["SDK_HEADERS"])
        )


class SdkMeta:
    MAP_FILE_SUBST = "SDK_MAP_FILE_SUBST"

    def __init__(self, env, tree_builder: "SdkTreeBuilder"):
        self.env = env
        self.treebuilder = tree_builder

    def save_to(self, json_manifest_path: str):
        meta_contents = {
            "sdk_symbols": self.treebuilder.build_sdk_file_path(
                self.env["SDK_DEFINITION"].path
            ),
            "cc_args": self._wrap_scons_vars("$CCFLAGS $_CCCOMCOM"),
            "cpp_args": self._wrap_scons_vars("$CXXFLAGS $CCFLAGS $_CCCOMCOM"),
            "linker_args": self._wrap_scons_vars("$LINKFLAGS"),
            "linker_libs": self.env.subst("${LIBS}"),
            "app_ep_subst": self.env.subst("${APP_ENTRY}"),
            "sdk_path_subst": self.env.subst("${SDK_DIR_SUBST}"),
            "map_file_subst": self.MAP_FILE_SUBST,
            "hardware": self.env.subst("${TARGET_HW}"),
        }
        serialized = json.dumps(meta_contents, indent=4)
        try:
            manifest_stat = os.lstat(json_manifest_path)
        except FileNotFoundError:
            manifest_stat = None

        if manifest_stat is not None:
            if stat.S_ISREG(manifest_stat.st_mode):
                try:
                    with open(json_manifest_path, "rt") as f:
                        if f.read() == serialized:
                            return
                except OSError:
                    pass
            elif stat.S_ISDIR(manifest_stat.st_mode):
                shutil.rmtree(json_manifest_path)
            else:
                os.unlink(json_manifest_path)

        parent_dir = os.path.dirname(os.path.abspath(json_manifest_path))
        if parent_dir:
            os.makedirs(parent_dir, exist_ok=True)
        with open(json_manifest_path, "wt") as f:
            f.write(serialized)

    def _wrap_scons_vars(self, vars: str):
        expanded_vars = self.env.subst(
            vars,
            target=Entry(self.MAP_FILE_SUBST),
        )
        return PosixPathWrapper.fixup_separators(expanded_vars)


class SdkTreeBuilder:
    SDK_DIR_SUBST = "SDK_ROOT_DIR"
    SDK_APP_EP_SUBST = "SDK_APP_EP_SUBST"
    HEADER_EXTENSIONS = [".h", ".hpp"]

    def __init__(self, env, target, source) -> None:
        self.env = env
        self.target = target
        self.source = source

        self.header_depends = []
        self.header_dirs = []

        self.target_sdk_dir_name = env.subst("f${TARGET_HW}_sdk")
        self.sdk_root_dir = target[0].Dir(".")
        self.sdk_deploy_dir = self.sdk_root_dir.Dir(self.target_sdk_dir_name)

        self.sdk_env = self.env.Clone(
            APP_ENTRY=self.SDK_APP_EP_SUBST,
            SDK_DIR_SUBST=self.SDK_DIR_SUBST,
        )

    def _parse_sdk_depends(self):
        deps_file = self.source[0]
        with open(deps_file.path, "rt") as deps_f:
            lines = LogicalLines(deps_f).readlines()
            _, depends = lines[0].split(":", 1)
            self.header_depends = list(
                filter(
                    lambda fname: any(map(fname.endswith, self.HEADER_EXTENSIONS)),
                    depends.split(),
                ),
            )
            self.header_depends.append(self.sdk_env.subst("${LINKER_SCRIPT_PATH}"))
            self.header_depends.append(self.sdk_env.subst("${SDK_DEFINITION}"))
            self.header_dirs = sorted(
                set(map(os.path.normpath, map(os.path.dirname, self.header_depends)))
            )

    def _generate_sdk_meta(self):
        filtered_paths = ["."]
        full_fw_paths = list(
            map(
                os.path.normpath,
                (
                    self.sdk_env.Dir(inc_dir).relpath
                    for inc_dir in self.sdk_env["CPPPATH"]
                ),
            )
        )

        sdk_dirs = ", ".join(f"'{dir}'" for dir in self.header_dirs)
        filtered_paths.extend(
            filter(lambda path: path in sdk_dirs, full_fw_paths),
        )
        filtered_paths = list(map(self.build_sdk_file_path, filtered_paths))

        self.sdk_env.Replace(
            CPPPATH=filtered_paths,
            ORIG_LINKER_SCRIPT_PATH=self.env["LINKER_SCRIPT_PATH"],
            LINKER_SCRIPT_PATH=self.build_sdk_file_path("${ORIG_LINKER_SCRIPT_PATH}"),
        )
        meta = SdkMeta(self.sdk_env, self)
        meta.save_to(self.target[0].path)

    def build_sdk_file_path(self, orig_path: str) -> str:
        return PosixPathWrapper.fix_path(
            posixpath.normpath(
                posixpath.join(
                    self.SDK_DIR_SUBST,
                    self.target_sdk_dir_name,
                    orig_path,
                )
            )
        )

    def emitter(self, target, source, env):
        target_folder = target[0]
        target = [target_folder.File("sdk.opts")]
        return target, source

    @staticmethod
    def _add_ancestor_dirs(path: str, root: str, expected_dirs: set[str]):
        parent = os.path.dirname(path)
        while parent and parent != root and parent not in expected_dirs:
            if os.path.commonpath([root, parent]) != root:
                break
            expected_dirs.add(parent)
            next_parent = os.path.dirname(parent)
            if next_parent == parent:
                break
            parent = next_parent

    def _run_deploy_commands(self):
        sdk_root = os.path.abspath(self.sdk_root_dir.path)
        sdk_opts_path = os.path.abspath(self.target[0].path)

        expected_files: dict[str, str] = {}
        expected_dirs: set[str] = set()

        sdk_deploy_abs = os.path.abspath(self.sdk_deploy_dir.path)
        if sdk_deploy_abs != sdk_root:
            expected_dirs.add(sdk_deploy_abs)
            self._add_ancestor_dirs(sdk_deploy_abs, sdk_root, expected_dirs)

        for dirpath in self.header_dirs:
            dir_abs = os.path.abspath(self.sdk_deploy_dir.Dir(dirpath).path)
            if dir_abs != sdk_root:
                expected_dirs.add(dir_abs)
                self._add_ancestor_dirs(dir_abs, sdk_root, expected_dirs)

        for header in self.header_depends:
            src_path = os.path.abspath(header)
            dst_path = os.path.abspath(self.sdk_deploy_dir.File(header).path)
            expected_files[dst_path] = src_path
            self._add_ancestor_dirs(dst_path, sdk_root, expected_dirs)

        existing_dirs: set[str] = set()
        if os.path.isdir(sdk_root):
            existing_dirs.add(sdk_root)
            for root, dirs, files in os.walk(sdk_root, topdown=False):
                for filename in files:
                    full_path = os.path.join(root, filename)
                    if full_path == sdk_opts_path:
                        continue
                    if full_path not in expected_files:
                        os.unlink(full_path)
                for dirname in dirs:
                    dir_path = os.path.join(root, dirname)
                    if os.path.islink(dir_path):
                        os.unlink(dir_path)
                    elif dir_path not in expected_dirs:
                        os.rmdir(dir_path)
                    else:
                        existing_dirs.add(dir_path)

        if sdk_root not in existing_dirs:
            os.makedirs(sdk_root, exist_ok=True)
        for dir_path in sorted(expected_dirs - existing_dirs):
            os.makedirs(dir_path, exist_ok=True)

        for dst_path, src_path in expected_files.items():
            src_stat = os.stat(src_path)
            try:
                dst_stat = os.lstat(dst_path)
                if (
                    stat.S_ISREG(dst_stat.st_mode)
                    and dst_stat.st_size == src_stat.st_size
                    and dst_stat.st_mtime_ns == src_stat.st_mtime_ns
                ):
                    continue
                os.unlink(dst_path)
            except FileNotFoundError:
                pass
            os.makedirs(os.path.dirname(dst_path), exist_ok=True)
            shutil.copy2(src_path, dst_path)

    def deploy_action(self):
        self._parse_sdk_depends()
        self._run_deploy_commands()
        self._generate_sdk_meta()


def _deploy_sdk_header_tree_action(target, source, env):
    sdk_tree = SdkTreeBuilder(env, target, source)
    return sdk_tree.deploy_action()


def _deploy_sdk_header_tree_emitter(target, source, env):
    sdk_tree = SdkTreeBuilder(env, target, source)
    return sdk_tree.emitter(target, source, env)


def gen_sdk_data(sdk_cache: SdkCache, slot_symbols: dict[str, int] | None = None):
    api_def = []
    api_def.extend(
        (f"#include <{h.name}>" for h in sdk_cache.get_headers()),
    )
    api_def.append('#pragma GCC diagnostic ignored "-Wdeprecated-declarations"')

    api_def.append(f"const int elf_api_version = {sdk_cache.version.as_int()};")

    api_def.append(
        "static constexpr auto elf_api_table = sort(create_array_t<sym_entry>("
    )

    slot_symbols = slot_symbols or {}
    api_lines = []
    for fun_def in sdk_cache.get_functions():
        if fun_def.name in slot_symbols:
            api_lines.append(
                f"API_SLOT_SYMBOL({fun_def.name}, {slot_symbols[fun_def.name]})"
            )
        else:
            api_lines.append(
                f"API_METHOD({fun_def.name}, {fun_def.returns}, ({fun_def.params}))"
            )

    for var_def in sdk_cache.get_variables():
        if var_def.name in slot_symbols:
            api_lines.append(
                f"API_SLOT_SYMBOL({var_def.name}, {slot_symbols[var_def.name]})"
            )
        else:
            api_lines.append(f"API_VARIABLE({var_def.name}, {var_def.var_type })")

    api_def.append(",\n".join(api_lines))

    api_def.append("));")
    return api_def


def _check_sdk_is_up2date(sdk_cache: SdkCache):
    if not sdk_cache.is_buildable():
        raise UserError(
            "SDK version is not finalized, please review changes and re-run operation. See AppsOnSDCard.md for more details"
        )


def _validate_api_cache(source, target, env):
    # print(f"Generating SDK for {source[0]} to {target[0]}")
    current_sdk = SdkCollector()
    current_sdk.process_source_file_for_sdk(source[0].path)
    for h in env["SDK_HEADERS"]:
        current_sdk.add_header_to_sdk(pathlib.Path(h.srcnode().path).as_posix())

    sdk_cache = SdkCache(target[0].path)
    sdk_cache.validate_api(current_sdk.get_api())
    sdk_cache.save()
    _check_sdk_is_up2date(sdk_cache)


def _generate_api_table(source, target, env):
    sdk_cache = SdkCache(source[0].path)
    _check_sdk_is_up2date(sdk_cache)

    slot_symbols = {}
    if slot_modules := env.get("SLOT_MODULES"):
        import audit_slot_imports

        root_dir = pathlib.Path(env.Dir("#").abspath)
        csv_path = pathlib.Path(source[0].abspath)
        for group, slot_id in slot_modules.items():
            sym_map = audit_slot_imports.load_api_symbol_groups(
                root_dir, csv_path, groups=(group,)
            )
            for sym_name in sym_map:
                slot_symbols[sym_name] = slot_id

    api_def = gen_sdk_data(sdk_cache, slot_symbols)
    with open(target[0].path, "wt") as f:
        f.write("\n".join(api_def))


def generate(env, **kw):
    if not env["VERBOSE"]:
        env.SetDefault(
            SDK_AMALGAMATE_HEADER_COMSTR="\tAPIPREP\t${TARGET}",
            SDK_AMALGAMATE_PP_COMSTR="\tAPIPP\t${TARGET}",
            SDKSYM_UPDATER_COMSTR="\tSDKCHK\t${TARGET}",
            APITABLE_GENERATOR_COMSTR="\tAPITBL\t${TARGET}",
            SDKTREE_COMSTR="\tSDKTREE\t${TARGET}",
        )

    # Filtering out things cxxheaderparser cannot handle
    env.SetDefault(
        SDK_PP_FLAGS=[
            '-D"_Static_assert(x,y)="',
            '-D"__asm__(x)="',
            '-D"__attribute__(x)="',
            "-Drestrict=",
            "-D_Noreturn=",
            "-D__restrict=",
            "-D__extension__=",
            "-D__inline=inline",
            "-D__inline__=inline",
        ]
    )

    env.AddMethod(ProcessSdkDepends)
    env.Append(
        BUILDERS={
            "ApiAmalgamator": Builder(
                emitter=_api_amalgam_emitter,
                action=[
                    Action(
                        _api_amalgam_gen_origin_header,
                        "$SDK_AMALGAMATE_HEADER_COMSTR",
                    ),
                    Action(
                        [
                            [
                                "$CC",
                                "-o",
                                "$TARGET",
                                "-E",
                                "-P",
                                "$CCFLAGS",
                                "$_CCCOMCOM",
                                "$SDK_PP_FLAGS",
                                "-MMD",
                                "${TARGET}.c",
                            ]
                        ],
                        "$SDK_AMALGAMATE_PP_COMSTR",
                    ),
                ],
                suffix=".i",
            ),
            "SDKHeaderTreeExtractor": Builder(
                action=Action(
                    _deploy_sdk_header_tree_action,
                    "$SDKTREE_COMSTR",
                ),
                emitter=_deploy_sdk_header_tree_emitter,
                src_suffix=".d",
            ),
            "ApiTableValidator": Builder(
                action=Action(
                    _validate_api_cache,
                    "$SDKSYM_UPDATER_COMSTR",
                ),
                suffix=".csv",
                src_suffix=".i",
            ),
            "ApiSymbolTable": Builder(
                action=Action(
                    _generate_api_table,
                    "$APITABLE_GENERATOR_COMSTR",
                ),
                suffix=".h",
                src_suffix=".csv",
            ),
        }
    )


def exists(env):
    return True
