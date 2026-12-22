import json
import logging
import os
import posixpath
import tempfile
from pathlib import Path

from flipper.utils import timestamp, file_md5
from flipper.utils.fstree import FsNode, compare_fs_trees

MANIFEST_VERSION = 0
HASH_CACHE_VERSION = 1


def _load_hash_cache(cache_path, logger):
    if not cache_path:
        return {}
    try:
        with open(cache_path, "r", encoding="utf-8") as fd:
            data = json.load(fd)
    except FileNotFoundError:
        return {}
    except (OSError, ValueError) as exc:
        logger.warning(
            f'Ignoring unreadable or corrupt hash cache "{cache_path}": {exc}'
        )
        return {}

    if (
        not isinstance(data, dict)
        or data.get("version") != HASH_CACHE_VERSION
        or not isinstance(data.get("entries"), dict)
    ):
        logger.warning(f'Ignoring invalid hash cache schema in "{cache_path}"')
        return {}

    cache = {}
    for rel_path, entry in data["entries"].items():
        if not isinstance(rel_path, str) or not isinstance(entry, dict):
            continue
        size = entry.get("size")
        mtime_ns = entry.get("mtime_ns")
        md5 = entry.get("md5")
        if (
            isinstance(size, int)
            and not isinstance(size, bool)
            and size >= 0
            and isinstance(mtime_ns, int)
            and not isinstance(mtime_ns, bool)
            and isinstance(md5, str)
            and len(md5) == 32
        ):
            cache[(rel_path, size, mtime_ns)] = md5
    return cache


def _save_hash_cache(cache_path, entries, logger):
    if not cache_path:
        return
    cache_dir = os.path.dirname(os.path.abspath(cache_path))
    tmp_path = None
    try:
        if cache_dir:
            os.makedirs(cache_dir, exist_ok=True)
        payload = {
            "version": HASH_CACHE_VERSION,
            "entries": entries,
        }
        fd, tmp_path = tempfile.mkstemp(
            prefix=".manifest_cache_",
            suffix=".tmp",
            dir=cache_dir or None,
        )
        with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as tmp_file:
            json.dump(payload, tmp_file, sort_keys=True)
        os.replace(tmp_path, cache_path)
        tmp_path = None
    except OSError as exc:
        logger.warning(f'Failed to write hash cache "{cache_path}": {exc}')
    finally:
        if tmp_path is not None:
            try:
                os.unlink(tmp_path)
            except OSError:
                pass


class ManifestRecord:
    tag = None

    @staticmethod
    def fromLine(line):
        raise NotImplementedError

    def toLine(self):
        raise NotImplementedError

    def _unpack(self, manifest, key, nodetype):
        key, value = manifest.readline().split(":", 1)
        assert key == key
        return nodetype(value)


MANIFEST_TAGS_RECORDS = {}


def addManifestRecord(record: ManifestRecord):
    assert record.tag
    MANIFEST_TAGS_RECORDS[record.tag] = record


class ManifestRecordVersion(ManifestRecord):
    tag = "V"

    def __init__(self, version):
        self.version = version

    @staticmethod
    def fromLine(line):
        return ManifestRecordVersion(int(line))

    def toLine(self):
        return f"{self.tag}:{self.version}\n"


addManifestRecord(ManifestRecordVersion)


class ManifestRecordTimestamp(ManifestRecord):
    tag = "T"

    def __init__(self, timestamp: int):
        self.timestamp = int(timestamp)

    @staticmethod
    def fromLine(line):
        return ManifestRecordTimestamp(int(line))

    def toLine(self):
        return f"{self.tag}:{self.timestamp}\n"


addManifestRecord(ManifestRecordTimestamp)


class ManifestRecordDirectory(ManifestRecord):
    tag = "D"

    def __init__(self, path: str):
        self.path = path

    @staticmethod
    def fromLine(line):
        return ManifestRecordDirectory(line)

    def toLine(self):
        return f"{self.tag}:{self.path}\n"


addManifestRecord(ManifestRecordDirectory)


class ManifestRecordFile(ManifestRecord):
    tag = "F"

    def __init__(self, path: str, md5: str, size: int):
        self.path = path
        self.md5 = md5
        self.size = size

    @staticmethod
    def fromLine(line):
        data = line.split(":", 3)
        return ManifestRecordFile(data[2], data[0], int(data[1]))

    def toLine(self):
        return f"{self.tag}:{self.md5}:{self.size}:{self.path}\n"


addManifestRecord(ManifestRecordFile)


class Manifest:
    def __init__(self, timestamp_value=None):
        self.version = None
        self.records = []
        self.records.append(ManifestRecordVersion(MANIFEST_VERSION))
        self.records.append(ManifestRecordTimestamp(timestamp_value or timestamp()))
        self.logger = logging.getLogger(self.__class__.__name__)

    def load(self, filename):
        with open(filename, "r") as manifest:
            for line in manifest.readlines():
                line = line.strip()
                if len(line) == 0:
                    continue
                tag, line = line.split(":", 1)
                record = MANIFEST_TAGS_RECORDS[tag].fromLine(line)
                self.records.append(record)

    def save(self, filename):
        with open(filename, "w+", newline="\n") as manifest:
            for record in self.records:
                manifest.write(record.toLine())

    def addDirectory(self, path):
        self.records.append(ManifestRecordDirectory(path))

    def addFile(self, path, md5, size):
        self.records.append(ManifestRecordFile(path, md5, size))

    def create(self, directory_path, ignore_files=["Manifest"], hash_cache_path=None):
        hash_cache = (
            _load_hash_cache(hash_cache_path, self.logger) if hash_cache_path else {}
        )
        new_cache_entries = {}
        for root, dirs, files in os.walk(directory_path):
            dirs.sort()
            files.sort()
            relative_root = root.replace(directory_path, "", 1)
            if relative_root:
                relative_root = Path(relative_root).as_posix()
            if relative_root.startswith("/"):
                relative_root = relative_root[1:]
            # process directories
            for dirname in dirs:
                relative_dir_path = posixpath.join(relative_root, dirname)
                self.logger.debug(f'Adding directory: "{relative_dir_path}"')
                self.addDirectory(relative_dir_path)
            # Process files
            for file in files:
                relative_file_path = posixpath.join(relative_root, file)
                if file in ignore_files:
                    self.logger.info(f'Skipping file "{relative_file_path}"')
                    continue
                full_file_path = posixpath.join(root, file)
                st = os.stat(full_file_path)
                size = st.st_size
                mtime_ns = st.st_mtime_ns
                md5 = hash_cache.get((relative_file_path, size, mtime_ns))
                if md5 is None:
                    md5 = file_md5(full_file_path)
                if hash_cache_path:
                    new_cache_entries[relative_file_path] = {
                        "size": size,
                        "mtime_ns": mtime_ns,
                        "md5": md5,
                    }
                self.logger.debug(f'Adding file: "{relative_file_path}"')
                self.addFile(
                    relative_file_path,
                    md5,
                    size,
                )
        if hash_cache_path:
            _save_hash_cache(hash_cache_path, new_cache_entries, self.logger)

    def toFsTree(self):
        root = FsNode("", FsNode.NodeType.Directory)
        for record in self.records:
            if isinstance(record, ManifestRecordDirectory):
                root.addDirectory(record.path)
            elif isinstance(record, ManifestRecordFile):
                root.addFile(record.path, record.md5, record.size)
        return root

    @staticmethod
    def compare(left: "Manifest", right: "Manifest"):
        return compare_fs_trees(left.toFsTree(), right.toFsTree())
