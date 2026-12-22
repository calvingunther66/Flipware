import argparse
import gzip
import io
import tarfile

from .heatshrink_stream import HeatshrinkDataStreamHeader

FLIPPER_TAR_FORMAT = tarfile.USTAR_FORMAT

TAR_HEATSHRINK_EXTENSION = ".ths"
TAR_GZIP_EXTENSION = ".tar.gz"


def tar_sanitizer_filter(tarinfo: tarfile.TarInfo):
    tarinfo.gid = tarinfo.uid = 0
    tarinfo.mtime = 0
    tarinfo.uname = tarinfo.gname = "furippa"
    if tarinfo.type == tarfile.DIRTYPE:
        tarinfo.mode = 0o40755  # drwxr-xr-x
    else:
        tarinfo.mode = 0o644  # ?rw-r--r--
    return tarinfo


def make_tar_sanitizer_filter(exclude_pycache: bool = False):
    if not exclude_pycache:
        return tar_sanitizer_filter

    def _filter(tarinfo: tarfile.TarInfo):
        parts = tarinfo.name.split("/")
        if "__pycache__" in parts or tarinfo.name.endswith((".pyc", ".pyo")):
            return None
        return tar_sanitizer_filter(tarinfo)

    return _filter


def create_gzip_tarball(
    src_dir,
    output_name,
    arcname="",
    exclude_pycache=False,
    gz_level=9,
):
    tar_filter = make_tar_sanitizer_filter(exclude_pycache=exclude_pycache)
    with (
        open(output_name, "wb") as raw_f,
        gzip.GzipFile(
            filename="",
            mode="wb",
            fileobj=raw_f,
            compresslevel=gz_level,
            mtime=0,
        ) as gz_f,
        tarfile.open(
            fileobj=gz_f,
            mode="w:",
            format=FLIPPER_TAR_FORMAT,
        ) as tar,
    ):
        tar.add(src_dir, arcname=arcname, filter=tar_filter)


def compress_tree_tarball(
    src_dir,
    output_name,
    filter=tar_sanitizer_filter,
    hs_window=13,
    hs_lookahead=6,
    gz_level=9,
):
    plain_tar = io.BytesIO()
    with tarfile.open(
        fileobj=plain_tar,
        mode="w:",
        format=FLIPPER_TAR_FORMAT,
    ) as tarball:
        tarball.add(src_dir, arcname="", filter=filter)
    plain_tar.seek(0)
    src_data = plain_tar.read()

    if output_name.endswith(TAR_HEATSHRINK_EXTENSION):
        import heatshrink2

        compressed = heatshrink2.compress(
            src_data, window_sz2=hs_window, lookahead_sz2=hs_lookahead
        )
        header = HeatshrinkDataStreamHeader(hs_window, hs_lookahead)
        compressed = header.pack() + compressed

    elif output_name.endswith(TAR_GZIP_EXTENSION):
        compressed = gzip.compress(src_data, compresslevel=gz_level, mtime=0)

    else:
        compressed = src_data

    with open(output_name, "wb") as f:
        f.write(compressed)
    return len(src_data), len(compressed)


def _parse_args(argv=None):
    parser = argparse.ArgumentParser(
        description="Create a deterministic USTAR gzip tarball."
    )
    parser.add_argument("src_dir", help="Source directory to archive")
    parser.add_argument("output", help="Output .tgz/.tar.gz archive path")
    parser.add_argument(
        "--arcname",
        default="",
        help="Root archive name for src_dir (default: empty)",
    )
    parser.add_argument(
        "--exclude-pycache",
        action="store_true",
        help="Exclude __pycache__ directories and .pyc/.pyo files",
    )
    return parser.parse_args(argv)


def main(argv=None):
    args = _parse_args(argv)
    create_gzip_tarball(
        args.src_dir,
        args.output,
        arcname=args.arcname,
        exclude_pycache=args.exclude_pycache,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
