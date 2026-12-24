import fnmatch

import SCons
from fbt.util import GLOB_FILE_EXCLUSION
from SCons.Node.FS import has_glob_magic
from SCons.Script import Flatten


def _get_glob_cache(env, node):
    fs = getattr(node, "fs", None)
    if fs is not None:
        cache = getattr(fs, "_fbt_glob_cache", None)
        if cache is None:
            cache = {}
            fs._fbt_glob_cache = cache
        return cache
    cache = env.get("_FBT_GLOB_CACHE") if hasattr(env, "get") else None
    if cache is None:
        cache = {}
        if hasattr(env, "__setitem__"):
            env["_FBT_GLOB_CACHE"] = cache
    return cache


def _list_dir_cached(node, cache):
    entries = cache.get(node)
    if entries is None:
        entries = tuple(node.glob("*", source=True))
        cache[node] = entries
    return entries


def _split_pattern_segments(pattern):
    parts = [p for p in pattern.replace("\\", "/").split("/") if p and p != "."]
    return tuple(parts)


def _normalize_excludes(exclude):
    raw_excludes = list(dict.fromkeys(Flatten(exclude) + GLOB_FILE_EXCLUSION))
    single_excludes = []
    multi_excludes = []
    for excl in raw_excludes:
        segs = _split_pattern_segments(excl)
        if len(segs) == 1:
            single_excludes.append(segs[0])
        elif len(segs) > 1:
            multi_excludes.append(segs)
    return tuple(dict.fromkeys(single_excludes)), tuple(dict.fromkeys(multi_excludes))


def _is_excluded_name(name, single_excludes):
    return any(fnmatch.fnmatch(name, pat) for pat in single_excludes)


def _match_segments(node, segments, single_excludes, cache):
    current = (node,)
    last_idx = len(segments) - 1
    for idx, seg in enumerate(segments):
        next_nodes = []
        is_last = idx == last_idx
        for cur in current:
            if not isinstance(cur, SCons.Node.FS.Dir):
                continue
            for child in _list_dir_cached(cur, cache):
                if _is_excluded_name(child.name, single_excludes):
                    continue
                if fnmatch.fnmatch(child.name, seg):
                    if is_last or isinstance(child, SCons.Node.FS.Dir):
                        next_nodes.append(child)
        if not next_nodes:
            return []
        current = next_nodes
    return current


def _glob_recursive(
    node,
    match_all,
    single_patterns,
    multi_patterns,
    single_excludes,
    multi_excludes,
    cache,
    results,
    seen,
):
    children = _list_dir_cached(node, cache)
    visible_children = [
        child
        for child in children
        if not _is_excluded_name(child.name, single_excludes)
    ]

    for child in visible_children:
        if isinstance(child, SCons.Node.FS.Dir):
            _glob_recursive(
                child,
                match_all,
                single_patterns,
                multi_patterns,
                single_excludes,
                multi_excludes,
                cache,
                results,
                seen,
            )

    if match_all:
        for child in visible_children:
            if child not in seen:
                seen.add(child)
                results.append(child)
    elif single_patterns:
        for child in visible_children:
            if any(fnmatch.fnmatch(child.name, pat) for pat in single_patterns):
                if child not in seen:
                    seen.add(child)
                    results.append(child)

    if multi_patterns:
        excluded_multi = None
        if multi_excludes:
            excluded_multi = set()
            for excl_segs in multi_excludes:
                excluded_multi.update(_match_segments(node, excl_segs, (), cache))
        for pat_segs in multi_patterns:
            for match in _match_segments(node, pat_segs, single_excludes, cache):
                if excluded_multi and match in excluded_multi:
                    continue
                if match not in seen:
                    seen.add(match)
                    results.append(match)


def GlobRecursive(env, pattern, node=".", exclude=[]):
    if isinstance(node, str):
        node = env.Dir(node)

    if isinstance(pattern, str):
        patterns = (pattern,)
    else:
        patterns = tuple(dict.fromkeys(Flatten(pattern)))

    if not patterns:
        return []

    literal_patterns = []
    match_all = False
    single_patterns = []
    multi_patterns = []

    for pat in patterns:
        if has_glob_magic(pat):
            segs = _split_pattern_segments(pat)
            if len(segs) == 1:
                if segs[0] == "*":
                    match_all = True
                else:
                    single_patterns.append(segs[0])
            elif len(segs) > 1:
                multi_patterns.append(segs)
        else:
            literal_patterns.append(pat)

    results = []
    seen = set()

    if match_all or single_patterns or multi_patterns:
        single_excludes, multi_excludes = _normalize_excludes(exclude)
        cache = _get_glob_cache(env, node)
        _glob_recursive(
            node,
            match_all,
            tuple(dict.fromkeys(single_patterns)),
            tuple(dict.fromkeys(multi_patterns)),
            single_excludes,
            multi_excludes,
            cache,
            results,
            seen,
        )

    for lit in literal_patterns:
        file_node = node.File(lit)
        if file_node not in seen:
            seen.add(file_node)
            results.append(file_node)

    return results


def GatherSources(env, sources_list, node="."):
    sources_list = list(dict.fromkeys(Flatten(sources_list)))
    include_sources = [x for x in sources_list if not x.startswith("!")]
    exclude_sources = [x[1:] for x in sources_list if x.startswith("!")]
    if not include_sources:
        return []
    gathered_sources = env.GlobRecursive(
        include_sources,
        node,
        exclude=exclude_sources,
    )
    return gathered_sources


def generate(env):
    env.AddMethod(GlobRecursive)
    env.AddMethod(GatherSources)


def exists(env):
    return True
