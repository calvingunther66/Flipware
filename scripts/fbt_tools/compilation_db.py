"""
Implements the ability for SCons to emit a compilation database for the MongoDB project. See
http://clang.llvm.org/docs/JSONCompilationDatabase.html for details on what a compilation
database is, and why you might want one. The only user visible entry point here is
'env.CompilationDatabase'. This method takes an optional 'target' to name the file that
should hold the compilation database, otherwise, the file defaults to compile_commands.json,
which is the name that most clang tools search for by default.
"""

# Copyright 2020 MongoDB Inc.
#
# Permission is hereby granted, free of charge, to any person obtaining
# a copy of this software and associated documentation files (the
# "Software"), to deal in the Software without restriction, including
# without limitation the rights to use, copy, modify, merge, publish,
# distribute, sublicense, and/or sell copies of the Software, and to
# permit persons to whom the Software is furnished to do so, subject to
# the following conditions:
#
# The above copyright notice and this permission notice shall be included
# in all copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY
# KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
# WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
# NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE
# LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION
# OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
# WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
#

import fnmatch
import hashlib
import itertools
import json
from oslex import join, split

import SCons
from SCons.Tool.asm import ASPPSuffixes, ASSuffixes
from SCons.Tool.cc import CSuffixes
from SCons.Tool.cxx import CXXSuffixes

# Global list of object compilation entries collected during SConscript reading.
__COMPILATION_DB_ENTRIES = []

# We cache the tool path lookups to avoid doing them over and over again.
_TOOL_PATH_CACHE = {}


class _PerFileSubstitutionNeeded(Exception):
    """Raised when command substitution accesses per-file target/source attributes."""


class _SentinelNode:
    """Lightweight placeholder used to expand per-env compile command templates once."""

    __slots__ = ("_token",)

    def __init__(self, token):
        self._token = token

    def __str__(self):
        return self._token

    def for_signature(self):
        return self._token

    def get_subst_proxy(self):
        return self

    def rfile(self):
        return self

    def __getattr__(self, name):
        if name in ("is_literal", "escape"):
            raise AttributeError(name)
        raise _PerFileSubstitutionNeeded(name)


_SENTINEL_TARGET = _SentinelNode("__COMPILATIONDB_TARGET__")
_SENTINEL_SOURCE = _SentinelNode("__COMPILATIONDB_SOURCE__")


class _CompilationDbEntry:
    __slots__ = ("target", "source", "action", "comstr", "env")

    def __init__(self, target, source, action, comstr, env):
        self.target = target
        self.source = source
        self.action = action
        self.comstr = comstr
        self.env = env


def make_emit_compilation_DB_entry(comstr):
    """
    Effectively this creates a lambda function to capture:
    * command line
    * source
    * target
    :param comstr: unevaluated command line
    :return: an emitter which has captured the above
    """
    user_action = SCons.Action.Action(comstr)

    def emit_compilation_db_entry(target, source, env):
        """
        This emitter will be added to each c/c++ object build to capture the info needed
        for clang tools
        :param target: target node(s)
        :param source: source node(s)
        :param env: Environment for use building this node
        :return: target(s), source(s)
        """
        __COMPILATION_DB_ENTRIES.append(
            _CompilationDbEntry(
                target=target,
                source=source,
                action=user_action,
                comstr=comstr,
                env=env,
            )
        )

        return target, source

    return emit_compilation_db_entry


def __is_value_true(value):
    return value in [True, 1, "True", "true"]


def _resolve_tool_path(executable, env):
    if not executable:
        return executable
    if not (tool_path := _TOOL_PATH_CACHE.get(executable, None)):
        tool_path = env.WhereIs(executable) or executable
        _TOOL_PATH_CACHE[executable] = tool_path
    return tool_path


def _extract_executable(raw_command, binaries_to_omit):
    stripped = raw_command.lstrip()
    if not stripped:
        return ""
    if stripped[0] in ("'", '"'):
        tokens = split(stripped)
        while tokens and tokens[0] in binaries_to_omit:
            tokens.pop(0)
        return tokens[0] if tokens else ""

    tokens = stripped.split(None, len(binaries_to_omit) + 1)
    idx = 0
    while idx < len(tokens) and tokens[idx] in binaries_to_omit:
        idx += 1
    return tokens[idx] if idx < len(tokens) else ""


def _format_compile_command(entry):
    command = entry.action.strfunction(
        target=entry.target,
        source=entry.source,
        env=entry.env,
    )

    cmdline = split(command)
    binaries_to_omit = entry.env["COMPILATIONDB_OMIT_BINARIES"]
    while cmdline and (executable := cmdline[0]) in binaries_to_omit:
        cmdline.pop(0)

    if not cmdline:
        return ""

    executable = cmdline[0]
    if __is_value_true(entry.env["COMPILATIONDB_USE_BINARY_ABSPATH"]):
        executable = _resolve_tool_path(executable, entry.env)

    return join((executable, *cmdline[1:]))


def _iter_matching_entries(env):
    use_abspath = __is_value_true(env["COMPILATIONDB_USE_ABSPATH"])
    use_path_filter = env.subst("$COMPILATIONDB_PATH_FILTER")
    use_srcpath_filter = env.subst("$COMPILATIONDB_SRCPATH_FILTER")

    for entry in __COMPILATION_DB_ENTRIES:
        output_node = entry.target[0]
        output_file = output_node.abspath if use_abspath else output_node.path

        if use_path_filter and not fnmatch.fnmatch(output_file, use_path_filter):
            continue

        source_node = entry.source[0]
        if source_node.rfile().srcnode().exists():
            source_node = source_node.rfile().srcnode()

        source_file = source_node.abspath if use_abspath else source_node.path

        if use_srcpath_filter and not fnmatch.fnmatch(source_file, use_srcpath_filter):
            continue

        yield entry, source_file, output_file


def _hash_field(hasher, value):
    data = value.encode("utf-8")
    hasher.update(f"{len(data)}:".encode("ascii"))
    hasher.update(data)


def _compute_env_command_signature(entry):
    entry_env = entry.env
    binaries_to_omit = tuple(entry_env["COMPILATIONDB_OMIT_BINARIES"])
    use_binary_abspath = __is_value_true(entry_env["COMPILATIONDB_USE_BINARY_ABSPATH"])
    directory = entry_env.Dir("#").abspath

    try:
        template_cmd = entry.action.strfunction(
            target=[_SENTINEL_TARGET],
            source=[_SENTINEL_SOURCE],
            env=entry_env,
        )
    except (_PerFileSubstitutionNeeded, SCons.Errors.BuildError):
        return None

    resolved_executable = ""
    if use_binary_abspath:
        executable = _extract_executable(template_cmd, binaries_to_omit)
        resolved_executable = _resolve_tool_path(executable, entry_env)

    sig_hasher = hashlib.sha256()
    _hash_field(sig_hasher, directory)
    _hash_field(sig_hasher, template_cmd)
    _hash_field(sig_hasher, "\0".join(binaries_to_omit))
    _hash_field(sig_hasher, "1" if use_binary_abspath else "0")
    _hash_field(sig_hasher, resolved_executable)
    return sig_hasher.hexdigest()


def _compute_compilation_db_signature(env):
    hasher = hashlib.sha256()

    use_abspath = __is_value_true(env["COMPILATIONDB_USE_ABSPATH"])
    use_path_filter = env.subst("$COMPILATIONDB_PATH_FILTER")
    use_srcpath_filter = env.subst("$COMPILATIONDB_SRCPATH_FILTER")
    use_binary_abspath = __is_value_true(env["COMPILATIONDB_USE_BINARY_ABSPATH"])

    _hash_field(hasher, "1" if use_abspath else "0")
    _hash_field(hasher, use_path_filter)
    _hash_field(hasher, use_srcpath_filter)
    _hash_field(hasher, "1" if use_binary_abspath else "0")

    env_sig_cache = {}
    entry_digests = []

    for entry, source_file, output_file in _iter_matching_entries(env):
        entry_hasher = hashlib.sha256()
        _hash_field(entry_hasher, source_file)
        _hash_field(entry_hasher, output_file)

        if len(entry.target) == 1 and len(entry.source) == 1:
            cache_key = (id(entry.env), entry.comstr)
            if cache_key not in env_sig_cache:
                env_sig_cache[cache_key] = _compute_env_command_signature(entry)
            env_sig = env_sig_cache[cache_key]
        else:
            env_sig = None

        if env_sig is not None:
            _hash_field(entry_hasher, "T")
            _hash_field(entry_hasher, env_sig)
            _hash_field(entry_hasher, entry.target[0].path)
            _hash_field(entry_hasher, entry.source[0].path)
        else:
            entry_env = entry.env
            raw_cmd = entry.action.strfunction(
                target=entry.target,
                source=entry.source,
                env=entry_env,
            )
            binaries_to_omit = tuple(entry_env["COMPILATIONDB_OMIT_BINARIES"])
            entry_use_bin_abs = __is_value_true(
                entry_env["COMPILATIONDB_USE_BINARY_ABSPATH"]
            )
            resolved_executable = ""
            if entry_use_bin_abs:
                executable = _extract_executable(raw_cmd, binaries_to_omit)
                resolved_executable = _resolve_tool_path(executable, entry_env)
            _hash_field(entry_hasher, "F")
            _hash_field(entry_hasher, entry_env.Dir("#").abspath)
            _hash_field(entry_hasher, raw_cmd)
            _hash_field(entry_hasher, "\0".join(binaries_to_omit))
            _hash_field(entry_hasher, "1" if entry_use_bin_abs else "0")
            _hash_field(entry_hasher, resolved_executable)

        entry_digests.append(entry_hasher.hexdigest())

    entry_digests.sort()
    for entry_digest in entry_digests:
        _hash_field(hasher, entry_digest)

    return hasher.hexdigest()


def write_compilation_db(target, source, env):
    entries = []

    for entry, source_file, output_file in _iter_matching_entries(env):
        path_entry = {
            "directory": entry.env.Dir("#").abspath,
            "command": _format_compile_command(entry),
            "file": source_file,
            "output": output_file,
        }
        entries.append(path_entry)

    serialized = json.dumps(
        entries, sort_keys=True, indent=4, separators=(",", ": ")
    ).encode("utf-8")

    target_path = target[0].path
    try:
        with open(target_path, "rb") as existing_file:
            if existing_file.read() == serialized:
                return
    except OSError:
        pass

    with open(target_path, "wb") as output_file:
        output_file.write(serialized)


def scan_compilation_db(node, env, path):
    digest = _compute_compilation_db_signature(env)
    return [
        SCons.Node.Python.Value(
            digest,
            name=f"__compilation_db_sig:{node.path}",
        )
    ]


def compilation_db_emitter(target, source, env):
    """fix up the source/targets"""

    # Someone called env.CompilationDatabase('my_targetname.json')
    if not target and len(source) == 1:
        target = source

    # Default target name is compilation_db.json
    if not target:
        target = [
            "compile_commands.json",
        ]

    # No source should have been passed. Drop it.
    if source:
        source = []

    return target, source


def generate(env, **kwargs):
    static_obj, shared_obj = SCons.Tool.createObjBuilders(env)

    env.SetDefault(
        COMPILATIONDB_COMSTR=kwargs.get(
            "COMPILATIONDB_COMSTR", "Building compilation database $TARGET"
        ),
        COMPILATIONDB_USE_ABSPATH=False,
        COMPILATIONDB_PATH_FILTER="",
        COMPILATIONDB_SRCPATH_FILTER="",
        COMPILATIONDB_OMIT_BINARIES=[],
        COMPILATIONDB_USE_BINARY_ABSPATH=False,
    )

    components_by_suffix = itertools.chain(
        itertools.product(
            CSuffixes,
            [
                (static_obj, SCons.Defaults.StaticObjectEmitter, "$CCCOM"),
                (shared_obj, SCons.Defaults.SharedObjectEmitter, "$SHCCCOM"),
            ],
        ),
        itertools.product(
            CXXSuffixes,
            [
                (static_obj, SCons.Defaults.StaticObjectEmitter, "$CXXCOM"),
                (shared_obj, SCons.Defaults.SharedObjectEmitter, "$SHCXXCOM"),
            ],
        ),
        itertools.product(
            ASSuffixes,
            [(static_obj, SCons.Defaults.StaticObjectEmitter, "$ASCOM")],
            [(shared_obj, SCons.Defaults.SharedObjectEmitter, "$ASCOM")],
        ),
        itertools.product(
            ASPPSuffixes,
            [(static_obj, SCons.Defaults.StaticObjectEmitter, "$ASPPCOM")],
            [(shared_obj, SCons.Defaults.SharedObjectEmitter, "$ASPPCOM")],
        ),
    )

    for entry in components_by_suffix:
        suffix = entry[0]
        builder, base_emitter, command = entry[1]
        if emitter := builder.emitter.get(suffix, False):
            # We may not have tools installed which initialize all or any of
            # cxx, cc, or assembly. If not skip resetting the respective emitter.
            builder.emitter[suffix] = SCons.Builder.ListEmitter(
                [
                    emitter,
                    make_emit_compilation_DB_entry(command),
                ]
            )

    env.Append(
        BUILDERS={
            "CompilationDatabase": SCons.Builder.Builder(
                action=SCons.Action.Action(
                    write_compilation_db, "$COMPILATIONDB_COMSTR"
                ),
                target_scanner=SCons.Scanner.Scanner(
                    function=scan_compilation_db, node_class=None
                ),
                emitter=compilation_db_emitter,
                suffix="json",
            ),
        }
    )


def exists(env):
    return True
