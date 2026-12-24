import os
import subprocess

from ansi.color import fg
from SCons.Action import Action
from SCons.Builder import Builder
from SCons.Errors import StopError
from SCons.Node.FS import Dir


def _icons_emitter(target, source, env):
    icon_src_dir = env["ICON_SRC_DIR"]
    icons_src = []
    for node in env.GlobRecursive("*", icon_src_dir):
        if isinstance(node, Dir):
            continue
        name = node.name
        if name.endswith(".png"):
            icons_src.append(node)
        elif name == "frame_rate":
            rel = icon_src_dir.rel_path(node).replace("\\", "/")
            if "/" in rel:
                icons_src.append(node)

    target = [
        target[0].File(env.subst("${ICON_FILE_NAME}.c")),
        target[0].File(env.subst("${ICON_FILE_NAME}.h")),
    ]
    return target, icons_src


def _proto_emitter(target, source, env):
    target = []
    for src in source:
        basename = os.path.splitext(src.name)[0]
        target.append(env.File(f"compiled/{basename}.pb.c"))
        target.append(env.File(f"compiled/{basename}.pb.h"))
    return target, source


def _dolphin_emitter(target, source, env):
    res_root_dir = source[0].Dir(env["DOLPHIN_RES_TYPE"])
    source = list()
    source.extend(env.GlobRecursive("*.*", res_root_dir.srcnode()))

    target_base_dir = target[0]
    env.Replace(_DOLPHIN_OUT_DIR=target[0])
    env.Replace(_DOLPHIN_SRC_DIR=res_root_dir)

    if env["DOLPHIN_RES_TYPE"] == "external":
        target = [target_base_dir.File("manifest.txt")]
        ## A detailed list of files to be generated
        # Not used ATM, becasuse it inflates the internal dependency graph too much
        # Preserve original paths, do .png -> .bm conversion
        # target.extend(
        #     map(
        #         lambda node: target_base_dir.File(
        #             res_root_dir.rel_path(node).replace(".png", ".bm")
        #         ),
        #         filter(lambda node: isinstance(node, File), source),
        #     )
        # )
    else:
        asset_basename = f"assets_dolphin_{env['DOLPHIN_RES_TYPE']}"
        target = [
            target_base_dir.File(asset_basename + ".c"),
            target_base_dir.File(asset_basename + ".h"),
        ]

    ## Debug output
    # print(
    #     f"Dolphin res type: {env['DOLPHIN_RES_TYPE']},\ntarget files:",
    #     list(f.path for f in target),
    #     f"\nsource files:",
    #     list(f.path for f in source),
    # )
    return target, source


def _packs_emitter(target, source, env):
    source_dir = source[0]
    target_dir = target[0]
    env.Replace(_PACKS_OUT_DIR=target_dir)
    env.Replace(_PACKS_SRC_DIR=source_dir)
    target = set()

    for node in env.GlobRecursive("*", source_dir.srcnode()):
        if isinstance(node, Dir):
            continue
        rel = source_dir.rel_path(node)
        parts = rel.replace("\\", "/").split("/")
        depth = len(parts)
        name = parts[-1]

        # Animations
        if depth >= 3 and parts[-2] == "Anims" and name == "manifest.txt":
            target.add(rel)
        elif depth >= 4 and parts[-3] == "Anims":
            if name.endswith(".bm"):
                target.add(rel)
            elif name.endswith(".png"):
                target.add(rel.removesuffix(".png") + ".bm")

        # Animated icons
        if depth >= 5 and parts[-4] == "Icons":
            if name == "meta":
                target.add(rel)
            elif name == "frame_rate":
                target.add(rel.removesuffix("frame_rate") + "meta")
            elif name.endswith(".bm"):
                target.add(rel)
            elif name.endswith(".png"):
                target.add(rel.removesuffix(".png") + ".bm")

        # Static icons
        if depth >= 4 and parts[-3] == "Icons":
            if name.endswith(".bmx"):
                target.add(rel)
            elif name.endswith(".png"):
                target.add(rel.removesuffix(".png") + ".bmx")

        # Fonts
        if depth >= 3 and parts[-2] == "Fonts":
            if name.endswith(".u8f"):
                target.add(rel)
            elif name.endswith(".c"):
                target.add(rel.removesuffix(".c") + ".u8f")

    target = [target_dir.File(path) for path in sorted(target)]
    return target, source


def __invoke_git(args, source_dir):
    cmd = ["git"]
    cmd.extend(args)
    return (
        subprocess.check_output(cmd, cwd=source_dir, stderr=subprocess.STDOUT)
        .strip()
        .decode()
    )


def _proto_ver_generator(target, source, env):
    target_file = target[0]
    src_dir = source[0].dir.abspath

    def fetch(unshallow=False):
        git_args = ["fetch", "--tags"]
        if unshallow:
            git_args.append("--unshallow")

        try:
            __invoke_git(git_args, source_dir=src_dir)
        except (OSError, subprocess.CalledProcessError):
            # Not great, not terrible
            print(fg.boldred("Git: fetch failed"))

    def describe():
        try:
            return __invoke_git(
                ["describe", "--tags", "--abbrev=0"],
                source_dir=src_dir,
            )
        except (OSError, subprocess.CalledProcessError):
            return None

    git_describe = describe()
    if not git_describe:
        fetch()
        git_describe = describe()
    if not git_describe:
        fetch(unshallow=True)
        git_describe = describe()

    if not git_describe:
        raise StopError("Failed to process git tags for protobuf versioning")

    git_major, git_minor = git_describe.split(".")
    version_file_data = (
        "#pragma once",
        f"#define PROTOBUF_MAJOR_VERSION {git_major}",
        f"#define PROTOBUF_MINOR_VERSION {git_minor}",
        "",
    )
    with open(str(target_file), "w") as file:
        file.write("\n".join(version_file_data))


def CompileIcons(
    env,
    target_dir,
    source_dir,
    *,
    icon_bundle_name="assets_icons",
    fw_bundle=False,
    add_include=False,
):
    try:
        os.mkdir(str(source_dir))
    except FileExistsError:
        pass
    return env.IconBuilder(
        target_dir,
        None,
        ICON_SRC_DIR=source_dir,
        ICON_FILE_NAME=icon_bundle_name,
        ICON_FW_BUNDLE=int(fw_bundle),
        ICON_ADD_INCLUDE=int(add_include),
    )


def generate(env):
    env.SetDefault(
        ASSETS_COMPILER="${FBT_SCRIPT_DIR}/assets.py",
        NANOPB_COMPILER="${ROOT_DIR}/lib/nanopb/generator/nanopb_generator.py",
    )
    env.AddMethod(CompileIcons)

    if not env["VERBOSE"]:
        env.SetDefault(
            ICONSCOMSTR="\tICONS\t${TARGET}",
            PROTOCOMSTR="\tPROTO\t${SOURCE}",
            DOLPHINCOMSTR="\tDOLPHIN\t${DOLPHIN_RES_TYPE}",
            PACKSCOMSTR="\tPACKS\t${SOURCE}",
            PBVERCOMSTR="\tPBVER\t${TARGET}",
        )

    env.Append(
        BUILDERS={
            "IconBuilder": Builder(
                action=Action(
                    [
                        [
                            "${PYTHON3}",
                            "${ASSETS_COMPILER}",
                            "icons",
                            "${ICON_SRC_DIR}",
                            "${TARGET.dir}",
                            "--filename",
                            "${ICON_FILE_NAME}",
                            "--fw-bundle",
                            "${ICON_FW_BUNDLE}",
                            "--add-include",
                            "${ICON_ADD_INCLUDE}",
                        ],
                    ],
                    "${ICONSCOMSTR}",
                ),
                emitter=_icons_emitter,
            ),
            "ProtoBuilder": Builder(
                action=Action(
                    [
                        [
                            "${PYTHON3}",
                            "${NANOPB_COMPILER}",
                            "-q",
                            "-I${SOURCE.dir.posix}",
                            "-D${TARGET.dir.posix}",
                            "${SOURCES.posix}",
                        ],
                    ],
                    "${PROTOCOMSTR}",
                ),
                emitter=_proto_emitter,
                suffix=".pb.c",
                src_suffix=".proto",
            ),
            "DolphinSymBuilder": Builder(
                action=Action(
                    [
                        [
                            "${PYTHON3}",
                            "${ASSETS_COMPILER}",
                            "dolphin",
                            "-s",
                            "dolphin_${DOLPHIN_RES_TYPE}",
                            "${_DOLPHIN_SRC_DIR}",
                            "${_DOLPHIN_OUT_DIR}",
                        ],
                    ],
                    "${DOLPHINCOMSTR}",
                ),
                emitter=_dolphin_emitter,
            ),
            "DolphinExtBuilder": Builder(
                action=Action(
                    [
                        [
                            "${PYTHON3}",
                            "${ASSETS_COMPILER}",
                            "dolphin",
                            "${_DOLPHIN_SRC_DIR}",
                            "${_DOLPHIN_OUT_DIR}",
                        ],
                    ],
                    "${DOLPHINCOMSTR}",
                ),
                emitter=_dolphin_emitter,
            ),
            "AssetPacksBuilder": Builder(
                action=Action(
                    [
                        [
                            "${PYTHON3}",
                            "${ASSETS_COMPILER}",
                            "packs",
                            "${_PACKS_SRC_DIR}",
                            "${_PACKS_OUT_DIR}",
                        ],
                    ],
                    "${PACKSCOMSTR}",
                ),
                emitter=_packs_emitter,
            ),
            "ProtoVerBuilder": Builder(
                action=Action(
                    _proto_ver_generator,
                    "${PBVERCOMSTR}",
                ),
            ),
        }
    )


def exists(env):
    return True
