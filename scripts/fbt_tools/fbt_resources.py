import os
import shutil
import stat

from SCons.Action import Action
from SCons.Builder import Builder
from SCons.Errors import StopError
from SCons.Node.FS import Dir, File


def __generate_resources_dist_entries(env):
    src_target_entries = []

    resources_root = env.Dir(env["RESOURCES_ROOT"])

    for app_artifacts in env["FW_EXTAPPS"].application_map.values():
        for _, dist_path in filter(
            lambda dist_entry: dist_entry[0], app_artifacts.dist_entries
        ):
            src_target_entries.append(
                (
                    app_artifacts.compact,
                    resources_root.File(dist_path),
                )
            )

    # Deploy apps' resources too
    resources_apps = env["APPBUILD"].apps.copy()
    resources_apps.extend(x.app for x in env["FW_EXTAPPS"].application_map.values())
    for app in resources_apps:
        if not app.resources:
            continue
        apps_resource_dir = app._appdir.Dir(app.resources)
        for res_file in env.GlobRecursive("*", apps_resource_dir):
            if not isinstance(res_file, File):
                continue
            src_target_entries.append(
                (
                    res_file,
                    resources_root.File(
                        res_file.get_path(apps_resource_dir),
                    ),
                )
            )

    # Deploy other stuff from _EXTRA_DIST
    for extra_dist in env["_EXTRA_DIST"]:
        if isinstance(extra_dist, tuple) and len(extra_dist) == 2:
            src_node, dest_rel = extra_dist
            src_target_entries.append((src_node, resources_root.File(dest_rel)))
        elif isinstance(extra_dist, Dir):
            src_target_entries.append(
                (
                    extra_dist,
                    resources_root.Dir(extra_dist.name),
                )
            )
        else:
            raise StopError(f"Unsupported extra dist type: {type(extra_dist)}")

    return src_target_entries


def _dist_cache_key(target):
    if not target:
        return ""
    first = target[0]
    if hasattr(first, "abspath"):
        return first.abspath
    return str(first)


def _node_abspath(node):
    return os.path.abspath(node.abspath if hasattr(node, "abspath") else node.path)


def _add_ancestor_dirs(path, root, expected_dirs):
    parent = os.path.dirname(path)
    while parent and parent != root:
        if os.path.commonpath([root, parent]) != root:
            break
        expected_dirs.add(parent)
        next_parent = os.path.dirname(parent)
        if next_parent == parent:
            break
        parent = next_parent


def _sync_resources_dir(resources_root, dist_entries):
    resources_root = os.path.abspath(resources_root)
    expected_files = {}
    expected_dirs = set()

    for src, dest in dist_entries:
        src_path = _node_abspath(src)
        dst_path = _node_abspath(dest)
        if isinstance(src, File):
            expected_files[dst_path] = src_path
            _add_ancestor_dirs(dst_path, resources_root, expected_dirs)
        elif isinstance(src, Dir):
            if not os.path.isdir(src_path):
                raise FileNotFoundError(src_path)
            expected_dirs.add(dst_path)
            _add_ancestor_dirs(dst_path, resources_root, expected_dirs)
            for root, dirs, files in os.walk(src_path):
                rel_root = os.path.relpath(root, src_path)
                dst_root = (
                    dst_path if rel_root == "." else os.path.join(dst_path, rel_root)
                )
                expected_dirs.add(dst_root)
                for dirname in dirs:
                    expected_dirs.add(os.path.join(dst_root, dirname))
                for filename in files:
                    expected_files[os.path.join(dst_root, filename)] = os.path.join(
                        root, filename
                    )
        else:
            raise StopError(f"Unsupported dist entry type: {type(src)}")

    manifest_path = os.path.join(resources_root, "Manifest")
    if os.path.isdir(resources_root):
        for root, dirs, files in os.walk(resources_root, topdown=False):
            for filename in files:
                full_path = os.path.join(root, filename)
                if full_path == manifest_path:
                    continue
                if full_path not in expected_files:
                    os.unlink(full_path)
            for dirname in dirs:
                dir_path = os.path.join(root, dirname)
                if os.path.islink(dir_path):
                    if dir_path not in expected_files:
                        os.unlink(dir_path)
                elif dir_path not in expected_dirs:
                    os.rmdir(dir_path)

    os.makedirs(resources_root, exist_ok=True)
    for dir_path in sorted(expected_dirs):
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


def _resources_dist_emitter(target, source, env):
    src_target_entries = __generate_resources_dist_entries(env)
    target_key = _dist_cache_key(target)
    entries_cache = dict(env.get("_RESOURCES_DIST_ENTRIES") or {})
    entries_cache[target_key] = src_target_entries
    env["_RESOURCES_DIST_ENTRIES"] = entries_cache
    source = list(map(lambda entry: entry[0], src_target_entries))
    return (target, source)


def _resources_dist_action(target, source, env):
    target_key = _dist_cache_key(target)
    cached_entries = env.get("_RESOURCES_DIST_ENTRIES")
    if isinstance(cached_entries, dict) and target_key in cached_entries:
        dist_entries = cached_entries[target_key]
    else:
        dist_entries = __generate_resources_dist_entries(env)
    assert len(dist_entries) == len(source)
    _sync_resources_dir(env.Dir(env["RESOURCES_ROOT"]).abspath, dist_entries)


def generate(env, **kw):
    env.SetDefault(
        ASSETS_COMPILER="${FBT_SCRIPT_DIR}/assets.py",
        RESOURCES_HASH_CACHE="${BUILD_DIR}/resources_md5_cache.json",
    )

    if not env["VERBOSE"]:
        env.SetDefault(
            RESOURCEDISTCOMSTR="\tRESDIST\t${RESOURCES_ROOT}",
            RESMANIFESTCOMSTR="\tMANIFST\t${TARGET}",
        )

    env.Append(
        BUILDERS={
            "ManifestBuilder": Builder(
                action=[
                    Action(
                        _resources_dist_action,
                        "${RESOURCEDISTCOMSTR}",
                    ),
                    Action(
                        [
                            [
                                "${PYTHON3}",
                                "${ASSETS_COMPILER}",
                                "manifest",
                                "${TARGET.dir.posix}",
                                "--timestamp=${GIT_UNIX_TIMESTAMP}",
                                "--hash-cache=${RESOURCES_HASH_CACHE}",
                            ]
                        ],
                        "${RESMANIFESTCOMSTR}",
                    ),
                ],
                emitter=_resources_dist_emitter,
            ),
        }
    )


def exists(env):
    return True
