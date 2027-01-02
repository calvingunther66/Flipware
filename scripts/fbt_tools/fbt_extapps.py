import os
import pathlib
import re
import stat
import threading
from dataclasses import dataclass, field
from functools import lru_cache

import fastfap
import SCons.Warnings
from ansi.color import fg
from fbt.appmanifest import FlipperApplication, FlipperAppType, FlipperManifestException
from fbt.elfmanifest import assemble_manifest_data
from fbt.fapassets import FileBundler
from fbt.sdk.cache import SdkCache
from fbt.util import resolve_real_dir_node
from SCons.Action import Action
from SCons.Builder import Builder
from SCons.Errors import UserError
from SCons.Node.FS import Entry, File

_FAP_META_SECTION = ".fapmeta"
_FAP_FILEASSETS_SECTION = ".fapassets"
_NFC_APP_API_HEADER = "applications/main/nfc/api/nfc_app_api_table_i.h"
_NFC_APP_SOURCE_PREFIXES = (
    "nfc_",
    "gallagher",
    "social_moscow",
    "troika",
)

_KNOWN_APP_API_SYMS = {
    # example_advanced_plugins app_api_table
    ("advanced_plugin",): (
        "app_api_accumulator_set",
        "app_api_accumulator_get",
        "app_api_accumulator_add",
        "app_api_accumulator_sub",
        "app_api_accumulator_mul",
    ),
    # js_app app_api_table, js_event_loop_api_table, js_gui_api_table
    ("js_",): (
        "js_delay_with_flags",
        "js_flags_set",
        "js_flags_wait",
        "js_module_get",
        "js_value_buffer_size",
        "js_value_parse",
        "js_event_loop_get_loop",
        "js_gui_make_view_factory",
        "js_gui_font_declaration",
    ),
    # metroflip_api_table
    (
        "atr_plugin",
        "bip_plugin",
        "calypso_plugin",
        "charliecard_plugin",
        "clipper_plugin",
        "gocard_plugin",
        "intertic_plugin",
        "itso_plugin",
        "metromoney_plugin",
        "myki_plugin",
        "nol_plugin",
        "opal_plugin",
        "renfe_regular_plugin",
        "renfe_sum10_plugin",
        "smartrider_plugin",
        "suica_plugin",
        "tmobilitat_plugin",
        "tmoney_plugin",
        "troika_plugin",
        "trt_plugin",
        "two_cities_plugin",
    ): (
        "metroflip_",
        "bit_slice_to_dec",
        "byte_to_binary",
        "read_calypso_data",
        "read_file",
        "apdu_success",
        "select_app",
        "mf_classic_key_cache_",
        "manage_keyfiles",
        "uid_to_string",
        "handle_keyfile_case",
        "get_calypso_",
        "get_network_",
        "is_calypso_",
        "free_calypso_",
        "guess_card_type",
        "get_intercode_",
        "show_navigo_",
        "get_opus_",
        "show_opus_",
        "get_ravkav_",
        "show_ravkav_",
        "mosgortrans_parse_transport_block",
        "render_section_header",
        "I_Suica_",
    ),
    # nfc_app_api_table
    _NFC_APP_SOURCE_PREFIXES: (
        "gallagher_deobfuscate_and_parse_credential",
        "GALLAGHER_CARDAX_ASCII",
        "mosgortrans_parse_transport_block",
        "render_section_header",
        "nfc_append_filename_string_when_present",
        "nfc_protocol_support_common_submenu_callback",
        "nfc_protocol_support_common_widget_callback",
        "nfc_protocol_support_common_on_enter_empty",
        "nfc_protocol_support_common_on_event_empty",
        "nfc_unlock_helper_setup_from_state",
        "nfc_unlock_helper_card_detected_handler",
    ),
    # totp app_api_table
    ("totp_",): (
        "totp_",
        "memset_s",
        "token_info_",
    ),
    # unit_tests_api_table
    ("test_js",): (
        "js_thread_run",
        "js_thread_stop",
        "js_value_buffer_size",
        "js_value_parse",
    ),
}


@dataclass(frozen=True)
class _SdkCacheSnapshot:
    is_buildable: bool
    version_int: int
    valid_names: frozenset[str]
    disabled_names: frozenset[str]


_SDK_CACHE_LOCK = threading.Lock()
_SDK_CACHE: dict[tuple[str, int, int, bool], _SdkCacheSnapshot] = {}

_APP_API_TABLE_SYMS_LOCK = threading.Lock()
_APP_API_TABLE_SYMS_CACHE: dict[tuple[str, int, int], tuple[str, ...]] = {}


def _matched_known_api_key(source_path: str):
    for source_names in _KNOWN_APP_API_SYMS:
        if any(source_name in source_path for source_name in source_names):
            return source_names
    return None


def _get_sdk_snapshot(
    sdk_path: str, load_version_only: bool = False
) -> _SdkCacheSnapshot:
    abs_path = os.path.abspath(sdk_path)
    st = os.stat(abs_path)
    key = (abs_path, st.st_mtime_ns, st.st_size, load_version_only)
    full_key = (abs_path, st.st_mtime_ns, st.st_size, False)
    with _SDK_CACHE_LOCK:
        snapshot = _SDK_CACHE.get(key)
        if snapshot is not None:
            return snapshot
        if load_version_only:
            full_snapshot = _SDK_CACHE.get(full_key)
            if full_snapshot is not None:
                return full_snapshot
        sdk_cache = SdkCache(abs_path, load_version_only=load_version_only)
        snapshot = _SdkCacheSnapshot(
            is_buildable=sdk_cache.is_buildable(),
            version_int=sdk_cache.version.as_int(),
            valid_names=(
                frozenset()
                if load_version_only
                else frozenset(sdk_cache.get_valid_names())
            ),
            disabled_names=(
                frozenset()
                if load_version_only
                else frozenset(sdk_cache.get_disabled_names())
            ),
        )
        _SDK_CACHE[key] = snapshot
        return snapshot


@dataclass
class FlipperExternalAppInfo:
    app: FlipperApplication
    compact: File | None = None
    debug: File | None = None
    validator: Entry | None = None
    # List of tuples (dist_to_sd, path)
    dist_entries: list[tuple[bool, str]] = field(default_factory=list)


class AppBuilder:
    @staticmethod
    def get_app_work_dir(env, app):
        return env["EXT_APPS_WORK_DIR"].Dir(app.appid)

    def __init__(self, env, app):
        self.fw_env = env
        self.app = app
        self.ext_apps_work_dir = env["EXT_APPS_WORK_DIR"]
        self.app_work_dir = self.get_app_work_dir(env, app)
        self.app_alias = f"fap_{self.app.appid}"
        self.icons_src = None
        self.externally_built_files = []
        self.private_libs = []

    def build(self):
        self._setup_app_env()
        self._build_external_files()
        self._compile_assets()
        self._build_private_libs()
        return self._build_app()

    def _setup_app_env(self):
        self.app_env = self.fw_env.Clone(
            FAP_SRC_DIR=self.app._appdir,
            FAP_WORK_DIR=self.app_work_dir,
        )
        self.app_env.Append(
            CCFLAGS=self.app.cflags,
            CPPDEFINES=[
                ("FAP_VERSION", f'\\"{".".join(map(str, self.app.fap_version))}\\"'),
                *self.app.cdefines,
            ],
        )
        self.app_env.VariantDir(self.app_work_dir, self.app._appdir, duplicate=False)

    def _build_external_files(self):
        if not self.app.fap_extbuild:
            return

        for external_file_def in self.app.fap_extbuild:
            self.externally_built_files.append(external_file_def.path)
            self.app_env.Alias(self.app_alias, external_file_def.path)
            self.app_env.AlwaysBuild(
                self.app_env.Command(
                    external_file_def.path,
                    None,
                    Action(
                        external_file_def.command,
                        "" if self.app_env["VERBOSE"] else "\tEXTCMD\t${TARGET}",
                    ),
                )
            )

    def _compile_assets(self):
        if not self.app.fap_icon_assets:
            return

        fap_icons = self.app_env.CompileIcons(
            self.app_work_dir,
            self.app._appdir.Dir(self.app.fap_icon_assets),
            icon_bundle_name=f"{self.app.fap_icon_assets_symbol or self.app.appid}_icons",
            add_include=True,
        )
        self.app_env.Alias("_fap_icons", fap_icons)
        self.fw_env.Append(_APP_ICONS=[fap_icons])
        self.icons_src = next(filter(lambda n: n.path.endswith(".c"), fap_icons))

    def _build_private_libs(self):
        for lib_def in self.app.fap_private_libs:
            self.private_libs.append(self._build_private_lib(lib_def))

    def _build_private_lib(self, lib_def):
        lib_src_root_path = self.app_work_dir.Dir("lib").Dir(lib_def.name)
        self.app_env.AppendUnique(
            CPPPATH=list(
                self.app_env.Dir(lib_src_root_path)
                .Dir(incpath)
                .srcnode()
                .rfile()
                .abspath
                for incpath in lib_def.fap_include_paths
            ),
        )

        lib_sources = self.app_env.GlobRecursive(lib_def.sources, lib_src_root_path)

        if len(lib_sources) == 0:
            raise UserError(f"No sources gathered for private library {lib_def}")

        private_lib_env = self.app_env.Clone()
        private_lib_env.AppendUnique(
            CCFLAGS=lib_def.cflags,
            CPPDEFINES=lib_def.cdefines,
            CPPPATH=list(
                map(
                    lambda cpath: resolve_real_dir_node(self.app._appdir.Dir(cpath)),
                    lib_def.cincludes,
                )
            ),
        )

        return private_lib_env.StaticLibrary(
            self.app_work_dir.File(lib_def.name),
            lib_sources,
        )

    def _build_app(self):
        if self.app.fap_file_assets:
            self.app._assets_dirs = [self.app._appdir.Dir(self.app.fap_file_assets)]

        # Libraries of the module slot that this app needs besides the one in the slot
        slot_libs = self.app_env.get("SLOT_EMBED_LIBS", {}).get(self.app.appid, [])

        self.app_env.Append(
            LIBS=[
                *self.app.fap_libs,
                *self.private_libs,
                *self.app.fap_libs,
                *slot_libs,
            ],
            CPPPATH=[self.app_env.Dir(self.app_work_dir), self.app._appdir],
        )

        app_sources = self.app_env.GatherSources(
            [self.app.sources, "!lib"], self.app_work_dir
        )

        if not app_sources:
            raise UserError(f"No source files found for {self.app.appid}")

        # Ensure that icons are included in the build, regardless of user-configured sources
        if self.icons_src and not self.icons_src in app_sources:
            app_sources.append(self.icons_src)

        ## Uncomment for debug
        # print(f"App sources for {self.app.appid}: {list(f.path for f in app_sources)}")

        app_artifacts = FlipperExternalAppInfo(self.app)
        app_artifacts.debug = self.app_env.Program(
            self.ext_apps_work_dir.File(f"{self.app.appid}_d.elf"),
            app_sources,
            APP_ENTRY=self.app.entry_point,
        )[0]

        app_artifacts.compact = self.app_env.EmbedAppMetadata(
            self.ext_apps_work_dir.File(f"{self.app.appid}.fap"),
            app_artifacts.debug,
            APP=self.app,
        )[0]

        if self.app.embeds_plugins:
            self.app._assets_dirs.append(self.app_work_dir.Dir("assets"))

        app_artifacts.validator = self.app_env.ValidateAppImports(
            app_artifacts.compact,
            _CHECK_APP=self.app.do_strict_import_checks
            and self.app_env.get("STRICT_FAP_IMPORT_CHECK"),
        )[0]

        if self.app.apptype == FlipperAppType.PLUGIN:
            for parent_app_id in self.app.requires:
                if self.app.fal_embedded:
                    parent_app = self.app._appmanager.get(parent_app_id)
                    if not parent_app:
                        raise UserError(
                            f"Embedded plugin {self.app.appid} requires unknown app {parent_app_id}"
                        )
                    self.app_env.Install(
                        target=self.get_app_work_dir(self.app_env, parent_app)
                        .Dir("assets")
                        .Dir("plugins"),
                        source=app_artifacts.compact,
                    )
                else:
                    fal_path = f"apps_data/{parent_app_id}/plugins/{app_artifacts.compact.name}"
                    deployable = True
                    # If it's a plugin for a non-deployable app, don't include it in the resources
                    if parent_app := self.app._appmanager.get(parent_app_id):
                        if not parent_app.is_default_deployable:
                            deployable = False
                    app_artifacts.dist_entries.append((deployable, fal_path))
        else:
            fap_path = f"apps/{self.app.fap_category}/{app_artifacts.compact.name}"
            app_artifacts.dist_entries.append(
                (self.app.is_default_deployable, fap_path)
            )

        self._configure_deps_and_aliases(app_artifacts)
        return app_artifacts

    def _configure_deps_and_aliases(self, app_artifacts: FlipperExternalAppInfo):
        # Extra things to clean up along with the app
        self.app_env.Clean(
            app_artifacts.debug,
            [*self.externally_built_files, self.app_work_dir],
        )

        # Create listing of the app
        app_elf_dump = self.app_env.ObjDump(app_artifacts.debug)
        self.app_env.Alias(f"{self.app_alias}_list", app_elf_dump)

        # Extra dependencies for the app - manifest values, icon file
        manifest_vals = {
            k: v
            for k, v in vars(self.app).items()
            if not k.startswith(FlipperApplication.PRIVATE_FIELD_PREFIX)
        }

        self.app_env.Depends(
            app_artifacts.compact,
            [self.app_env["SDK_DEFINITION"], self.app_env.Value(manifest_vals)],
        )
        if self.app.fap_icon:
            self.app_env.Depends(
                app_artifacts.compact,
                self.app_env.File(f"{self.app._apppath}/{self.app.fap_icon}"),
            )

        # Add dependencies on file assets
        for assets_dir in self.app._assets_dirs:
            glob_res = self.app_env.GlobRecursive("*", assets_dir)
            self.app_env.Depends(
                app_artifacts.compact,
                (*glob_res, assets_dir),
            )

        check_app = bool(
            self.app.do_strict_import_checks
            and self.app_env.get("STRICT_FAP_IMPORT_CHECK")
        )
        validator_deps = [
            self.app_env["SDK_DEFINITION"],
            self.app_env.Value(check_app),
        ]
        if slot_modules := self.app_env.get("SLOT_MODULES"):
            validator_deps.append(self.app_env.Value(slot_modules))
        if (
            _matched_known_api_key(app_artifacts.compact.path)
            is _NFC_APP_SOURCE_PREFIXES
        ):
            nfc_header = self.app_env.Dir("#").File(_NFC_APP_API_HEADER)
            if os.path.isfile(nfc_header.abspath):
                validator_deps.append(nfc_header)

        self.app_env.Depends(app_artifacts.validator, validator_deps)
        if self.app_env.get("FORCE"):
            self.app_env.AlwaysBuild(app_artifacts.validator)
        self.app_env.Alias(self.app_alias, app_artifacts.validator)


def BuildAppElf(env, app):
    app_builder = AppBuilder(env, app)
    env["EXT_APPS"][app.appid] = app_artifacts = app_builder.build()
    return app_artifacts


def prepare_app_metadata(target, source, env):
    metadata_node = next(filter(lambda t: t.name.endswith(_FAP_META_SECTION), target))

    sdk_snapshot = _get_sdk_snapshot(env["SDK_DEFINITION"].path, load_version_only=True)

    if not sdk_snapshot.is_buildable:
        raise UserError(
            "SDK version is not finalized, please review changes and re-run operation. See AppsOnSDCard.md for more details."
        )

    app = env["APP"]
    with open(metadata_node.abspath, "wb") as f:
        f.write(
            assemble_manifest_data(
                app_manifest=app,
                hardware_target=int(env.subst("$TARGET_HW")),
                sdk_version=sdk_snapshot.version_int,
            )
        )


def _check_slot_libraries(app_syms, app_path, env):
    """A module slot holds one library at a time, so an app can't import two that share one."""
    if not (slot_modules := env.get("SLOT_MODULES")):
        return
    layout = env["SLOT_LAYOUT"]
    csv_path = env["SDK_DEFINITION"].abspath
    needed = {
        group
        for symbol, groups in _get_slot_symbols(csv_path, tuple(slot_modules)).items()
        if symbol in app_syms
        for group in groups
    }
    if len({layout[group]["SLOT_ORIGIN"] for group in needed}) < len(needed):
        raise UserError(
            f"{app_path} imports from {' and '.join(sorted(needed))}, which can't be in "
            "flash at the same time. Add the smaller one to SLOT_EMBED_LIBS in "
            "firmware.scons, see documentation/ModuleSlots.md"
        )


@lru_cache(maxsize=None)
def _get_slot_symbols(csv_path, groups):
    import audit_slot_imports

    csv_path = pathlib.Path(csv_path)
    return audit_slot_imports.load_api_symbol_groups(
        csv_path.parents[2], csv_path, groups=groups
    )


def _validate_app_imports(target, source, env):
    sdk_snapshot = _get_sdk_snapshot(
        env["SDK_DEFINITION"].path, load_version_only=False
    )
    app_syms = set()
    with open(target[0].path) as f:
        for line in f:
            app_syms.add(line.split()[0])
    _check_slot_libraries(app_syms, source[0].path, env)
    unresolved_syms = app_syms - sdk_snapshot.valid_names
    ignore_syms = []
    matched_key = _matched_known_api_key(source[0].path)
    if matched_key is not None:
        sym_prefixes = _KNOWN_APP_API_SYMS[matched_key]
        if matched_key is _NFC_APP_SOURCE_PREFIXES:
            # Everything else the NFC app exports: read from the table itself so the list
            # cannot go stale (it used to be copied here by hand, and the protocol plugins
            # then warned about symbols that do resolve).
            sym_prefixes = (
                *sym_prefixes,
                *_app_api_table_syms(env, _NFC_APP_API_HEADER),
            )
        ignore_syms = [
            unresolved_sym
            for unresolved_sym in unresolved_syms
            if unresolved_sym.startswith(sym_prefixes)
        ]
    for ignore_sym in ignore_syms:
        unresolved_syms.remove(ignore_sym)
    if unresolved_syms:
        warning_msg = fg.brightyellow(
            f"{source[0].path}: app may not be runnable. Symbols not resolved using firmware's API: "
        ) + fg.brightmagenta(f"{unresolved_syms}")
        disabled_api_syms = unresolved_syms.intersection(sdk_snapshot.disabled_names)
        if disabled_api_syms:
            warning_msg += (
                fg.brightyellow(" (in API, but disabled: ")
                + fg.brightmagenta(f"{disabled_api_syms}")
                + fg.brightyellow(")")
            )
        if env.get("_CHECK_APP"):
            raise UserError(warning_msg)
        else:
            SCons.Warnings.warn(SCons.Warnings.LinkWarning, warning_msg)
            try:
                os.unlink(target[0].abspath)
            except FileNotFoundError:
                pass


def _app_api_table_syms(env, header):
    """Names exported by an app's API table header (API_METHOD / API_VARIABLE entries).

    The uFBT SDK ships scripts/ but not applications/, so the header is absent
    there. Return nothing then instead of failing every external app build.
    """
    path = os.path.abspath(env.Dir("#").File(header).abspath)
    try:
        st = os.stat(path)
    except OSError:
        return ()
    if not stat.S_ISREG(st.st_mode):
        return ()
    key = (path, st.st_mtime_ns, st.st_size)
    with _APP_API_TABLE_SYMS_LOCK:
        cached = _APP_API_TABLE_SYMS_CACHE.get(key)
        if cached is not None:
            return cached
        with open(path) as f:
            text = f.read()
        syms = tuple(re.findall(r"API_(?:METHOD|VARIABLE)\(\s*(\w+)", text))
        _APP_API_TABLE_SYMS_CACHE[key] = syms
        return syms


def GetExtAppByIdOrPath(env, app_dir):
    if not app_dir:
        raise UserError("APPSRC= not set")

    appmgr = env["APPMGR"]

    app = None
    try:
        # Maybe user passed an appid?
        app = appmgr.get(app_dir)
    except FlipperManifestException:
        # Look up path components in known app dirs
        for dir_part in reversed(pathlib.Path(app_dir).parts):
            if app := appmgr.find_by_appdir(dir_part):
                break

    if not app:
        raise UserError(f"Failed to resolve application for given APPSRC={app_dir}")

    app_artifacts = env["EXT_APPS"].get(app.appid, None)
    if not app_artifacts:
        raise UserError(
            f"Application {app.appid} is not configured to be built as external"
        )

    return app_artifacts


def _embed_app_metadata_emitter(target, source, env):
    app = env["APP"]

    # Hack: change extension for fap libs
    if app.apptype == FlipperAppType.PLUGIN:
        target[0].name = target[0].name.replace(".fap", ".fal")

    app_work_dir = AppBuilder.get_app_work_dir(env, app)
    app._section_fapmeta = app_work_dir.File(_FAP_META_SECTION)
    target.append(app._section_fapmeta)

    # At this point, we haven't added dir with embedded plugins to _assets_dirs yet
    if app._assets_dirs or app.embeds_plugins:
        app._section_fapfileassets = app_work_dir.File(_FAP_FILEASSETS_SECTION)
        target.append(app._section_fapfileassets)

    return (target, source)


def prepare_app_file_assets(target, source, env):
    files_section_node = next(
        filter(lambda t: t.name.endswith(_FAP_FILEASSETS_SECTION), target)
    )

    bundler = FileBundler(
        list(env.Dir(asset_dir).abspath for asset_dir in env["APP"]._assets_dirs)
    )
    bundler.export(files_section_node.abspath)


def run_fastfap(target, source, env):
    objcopy = env.subst("$OBJCOPY")
    objcopy_path = env.WhereIs(objcopy) or objcopy
    return fastfap.process_fap(
        target[0].abspath,
        objcopy_path,
        env=env["ENV"],
    )


def generate_embed_app_metadata_actions(source, target, env, for_signature):
    app = env["APP"]

    actions = [
        Action(prepare_app_metadata, "$APPMETA_COMSTR"),
    ]

    objcopy_args = [
        "${OBJCOPY}",
        "--remove-section",
        ".ARM.attributes",
        "--add-section",
        "${_FAP_META_SECTION}=${APP._section_fapmeta}",
        "--set-section-flags",
        "${_FAP_META_SECTION}=contents,noload,readonly,data",
    ]

    if app._section_fapfileassets:
        actions.append(Action(prepare_app_file_assets, "$APPFILE_COMSTR"))
        objcopy_args.extend(
            (
                "--add-section",
                "${_FAP_FILEASSETS_SECTION}=${APP._section_fapfileassets}",
                "--set-section-flags",
                "${_FAP_FILEASSETS_SECTION}=contents,noload,readonly,data",
            )
        )

    objcopy_args.extend(
        (
            "--strip-debug",
            "--strip-unneeded",
            "--add-gnu-debuglink=${SOURCE}",
            "${SOURCES}",
            "${TARGET}",
        )
    )

    actions.extend(
        (
            Action(
                [objcopy_args],
                "$APPMETAEMBED_COMSTR",
            ),
            Action(
                run_fastfap,
                "$FASTFAP_COMSTR",
                varlist=["OBJCOPY"],
            ),
        )
    )

    return Action(actions)


@dataclass
class AppDeploymentComponents:
    deploy_sources: dict[str, object] = field(default_factory=dict)
    validators: list[object] = field(default_factory=list)
    extra_launch_args: str = ""

    def add_app(self, app_artifacts):
        for _, ext_path in app_artifacts.dist_entries:
            self.deploy_sources[f"/ext/{ext_path}"] = app_artifacts.compact
        self.validators.append(app_artifacts.validator)


def _gather_app_components(env, appname) -> AppDeploymentComponents:
    components = AppDeploymentComponents()

    def _add_host_app_to_targets(host_app):
        artifacts_app_to_run = env["EXT_APPS"].get(host_app.appid, None)
        components.add_app(artifacts_app_to_run)
        for plugin in host_app._plugins:
            components.add_app(env["EXT_APPS"].get(plugin.appid, None))

    artifacts_app_to_run = env.GetExtAppByIdOrPath(appname)
    if artifacts_app_to_run.app.apptype == FlipperAppType.PLUGIN:
        # We deploy host app instead
        host_app = env["APPMGR"].get(artifacts_app_to_run.app.requires[0])

        if host_app:
            if host_app.apptype in [
                FlipperAppType.EXTERNAL,
                FlipperAppType.MENUEXTERNAL,
                FlipperAppType.SETTINGS,
            ]:
                components.add_app(host_app)
            else:
                # host app is a built-in app
                components.add_app(artifacts_app_to_run)
                if host_app.name:
                    components.extra_launch_args = f"-a {host_app.name}"
        else:
            raise UserError("Host app is unknown")
    else:
        _add_host_app_to_targets(artifacts_app_to_run.app)
    return components


def AddAppLaunchTarget(env, appname, launch_target_name):
    components = _gather_app_components(env, appname)
    target = env.PhonyTarget(
        launch_target_name,
        [
            [
                "${PYTHON3}",
                "${APP_RUN_SCRIPT}",
                "-p",
                "${FLIP_PORT}",
                "${EXTRA_ARGS}",
                "-s",
                "${SOURCES}",
                "-t",
                "${FLIPPER_FILE_TARGETS}",
            ]
        ],
        source=components.deploy_sources.values(),
        FLIPPER_FILE_TARGETS=components.deploy_sources.keys(),
        EXTRA_ARGS=components.extra_launch_args,
    )
    env.Alias(launch_target_name, components.validators)
    return target


def AddAppBuildTarget(env, appname, build_target_name):
    components = _gather_app_components(env, appname)
    env.Alias(build_target_name, components.validators)
    env.Alias(build_target_name, components.deploy_sources.values())


def generate(env, **kw):
    env.SetDefault(
        EXT_APPS_WORK_DIR=env.Dir(env["FBT_FAP_DEBUG_ELF_ROOT"]),
        APP_RUN_SCRIPT="${FBT_SCRIPT_DIR}/runfap.py",
    )
    if not env["VERBOSE"]:
        env.SetDefault(
            APPMETA_COMSTR="\tAPPMETA\t${TARGET}",
            APPFILE_COMSTR="\tAPPFILE\t${TARGET}",
            APPMETAEMBED_COMSTR="\tFAP\t${TARGET}",
            FASTFAP_COMSTR="\tFASTFAP\t${TARGET}",
            APPCHECK_COMSTR="\tAPPCHK\t${SOURCE}",
        )

    env.SetDefault(
        EXT_APPS={},  # appid -> FlipperExternalAppInfo
        EXT_LIBS={},
        _APP_ICONS=[],
        _FAP_META_SECTION=_FAP_META_SECTION,
        _FAP_FILEASSETS_SECTION=_FAP_FILEASSETS_SECTION,
    )

    env.AddMethod(BuildAppElf)
    env.AddMethod(GetExtAppByIdOrPath)
    env.AddMethod(AddAppLaunchTarget)
    env.AddMethod(AddAppBuildTarget)

    env.Append(
        BUILDERS={
            "EmbedAppMetadata": Builder(
                generator=generate_embed_app_metadata_actions,
                suffix=".fap",
                src_suffix=".elf",
                emitter=_embed_app_metadata_emitter,
            ),
            "ValidateAppImports": Builder(
                action=[
                    Action(
                        "@${NM} -P -u ${SOURCE} > ${TARGET}",
                        None,  # "$APPDUMP_COMSTR",
                    ),
                    Action(
                        _validate_app_imports,
                        "$APPCHECK_COMSTR",
                    ),
                ],
                suffix=".impsyms",
                src_suffix=".fap",
            ),
        }
    )


def exists(env):
    return True
