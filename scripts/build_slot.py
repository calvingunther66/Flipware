#!/usr/bin/env python3
"""Build helper for fixed-address XIP flash module slots.

Subcommands:
  externs  Emit EXTERN(...) linker script keeping firmware symbols used by a slot lib
  meta     Generate C slot header + sorted sym_entry table for linking the slot ELF
  stamp    Stamp image_size, payload_crc32, and fw_build_id into a raw slot binary
"""

import argparse
import csv
import pathlib
import struct
import subprocess
import sys
import zlib

SCRIPTS_DIR = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPTS_DIR))

import audit_slot_imports  # noqa: E402
from fbt import lto  # noqa: E402
from fbt.sdk.hashes import gnu_sym_hash  # noqa: E402

MODULE_SLOT_MAGIC = 0x4C534C46
MODULE_SLOT_ABI_VERSION = 2
# ModuleSlotHeader in lib/flipper_application/module_slots/module_slot_i.h
HEADER_FMT = "<IHHII8sIIIIIHH"
HEADER_SIZE = struct.calcsize(HEADER_FMT)
CRC_START = struct.calcsize("<IHHII8s")
PT_LOAD = 1


def _parse_elf32(elf_path: pathlib.Path):
    data = elf_path.read_bytes()
    if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
        raise ValueError(f"{elf_path} is not a little-endian ELF32 file")

    phoff, shoff = struct.unpack_from("<II", data, 28)
    phentsize, phnum, shentsize, shnum, shstrndx = struct.unpack_from(
        "<HHHHH", data, 42
    )

    sections = []
    for i in range(shnum):
        base = shoff + i * shentsize
        sections.append(struct.unpack_from("<IIIIIIIIII", data, base))

    segments = []
    for i in range(phnum):
        base = phoff + i * phentsize
        typ, offset, vaddr, paddr, filesz, memsz, flags, align = struct.unpack_from(
            "<IIIIIIII", data, base
        )
        if typ == PT_LOAD and filesz:
            segments.append((vaddr, offset, filesz))

    def read_vaddr(vaddr: int, size: int) -> bytes:
        for seg_vaddr, seg_off, seg_filesz in segments:
            if seg_vaddr <= vaddr and vaddr + size <= seg_vaddr + seg_filesz:
                pos = seg_off + (vaddr - seg_vaddr)
                return data[pos : pos + size]
        raise ValueError(f"Address 0x{vaddr:08X} (+{size}) not in any PT_LOAD segment")

    symbols = {}
    for _, typ, _, _, offset, size, link, _, _, _ in sections:
        if typ != 2:  # SHT_SYMTAB
            continue
        strtab_off = sections[link][4]
        for pos in range(offset, offset + size, 16):
            sym_name_off, value, sym_size, info, _, _ = struct.unpack_from(
                "<IIIBBH", data, pos
            )
            if not sym_name_off:
                continue
            end = data.index(b"\0", strtab_off + sym_name_off)
            name = data[strtab_off + sym_name_off : end].decode("utf-8", "replace")
            symbols.setdefault(name, value)

    return symbols, read_vaddr


def compute_fw_build_id(elf_path: pathlib.Path) -> int:
    symbols, read_vaddr = _parse_elf32(elf_path)
    if "firmware_api_interface" not in symbols:
        raise ValueError(f"firmware_api_interface symbol missing in {elf_path}")

    iface_ptr_addr = symbols["firmware_api_interface"]
    (iface_addr,) = struct.unpack("<I", read_vaddr(iface_ptr_addr, 4))
    # HashtableApiInterface: ElfApiInterface (8 B) + table_cbegin (4 B) + table_cend (4 B)
    table_cbegin, table_cend = struct.unpack("<II", read_vaddr(iface_addr + 8, 8))
    if table_cend <= table_cbegin:
        raise ValueError(
            f"Invalid firmware API table bounds: 0x{table_cbegin:08X}..0x{table_cend:08X}"
        )
    table_bytes = read_vaddr(table_cbegin, table_cend - table_cbegin)
    return zlib.crc32(table_bytes) & 0xFFFFFFFF


def cmd_externs(args):
    nm_out = subprocess.check_output(
        [args.nm, "-P", "-g", str(args.archive)], text=True
    )
    defined = set()
    undefined = set()
    for line in nm_out.splitlines():
        parts = line.split()
        if len(parts) < 2:
            continue
        sym, sym_type = parts[0], parts[1]
        if sym_type == "U":
            undefined.add(sym)
        else:
            defined.add(sym)

    needed = sorted(undefined - defined)
    wrappers = set(lto.WRAPPERS)
    lines = ["/* Auto-generated: preserve firmware symbols called by module slot */"]
    for sym in needed:
        if sym in wrappers:
            lines.append(f"EXTERN(__wrap_{sym})")
        elif sym.isidentifier():
            lines.append(f"EXTERN({sym})")

    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text("\n".join(lines) + "\n", encoding="utf-8")


def _load_slot_api_symbols(
    root: pathlib.Path, csv_path: pathlib.Path, group: str, extra: tuple[str, ...] = ()
):
    sym_map = audit_slot_imports.load_api_symbol_groups(root, csv_path, groups=(group,))
    with open(csv_path, newline="", encoding="utf-8") as f:
        rows = list(csv.DictReader(f))

    exported = [(name, "Function") for name in extra]
    for row in rows:
        if row["status"] != "+" or row["entry"] not in ("Function", "Variable"):
            continue
        if group in sym_map.get(row["name"], ()):
            exported.append((row["name"], row["entry"]))

    entries = []
    seen_hashes = {}
    for name, kind in exported:
        h = gnu_sym_hash(name)
        if h in seen_hashes:
            raise ValueError(f"Hash collision: {seen_hashes[h]} vs {name}")
        seen_hashes[h] = name
        entries.append((h, name, kind))

    entries.sort(key=lambda item: item[0])
    return entries


def cmd_meta(args):
    extra = tuple(filter(None, args.extra.split(",")))
    entries = _load_slot_api_symbols(args.root, args.csv, args.group, extra)
    decls = []
    rows = []
    for h, name, kind in entries:
        if kind == "Function":
            decls.append(f"extern void {name}(void);")
            addr_expr = f"(uint32_t)(&{name})"
        else:
            decls.append(f"extern const uint8_t {name}[];")
            addr_expr = f"(uint32_t)({name})"
        rows.append(f"    {{.hash = 0x{h:08X}UL, .address = {addr_expr}}},")

    src = [
        "/* Auto-generated module slot header and sorted symbol table */",
        "#include <flipper_application/module_slots/module_slot_i.h>",
        "",
        *decls,
        "",
        '__attribute__((section(".slot_header"), used))',
        "const ModuleSlotHeader module_slot_header = {",
        "    .magic = MODULE_SLOT_MAGIC,",
        "    .abi_version = MODULE_SLOT_ABI_VERSION,",
        f"    .slot_id = {args.slot_id}U,",
        "    .image_size = 0U,",
        "    .payload_crc32 = 0U,",
        "    .wear = {.loads = {[0 ... ModuleSlotIdCount - 2] = 0xFFFFU}, .check = 0xFFFFU},",
        "    .fw_build_id = 0U,",
        f"    .symbol_count = {len(entries)}U,",
        "};",
        "",
        '__attribute__((section(".slot_symtab"), used))',
        f"const struct sym_entry module_slot_symtab[{len(entries)}] = {{",
        *rows,
        "};",
        "",
    ]
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text("\n".join(src), encoding="utf-8")


def cmd_stamp(args):
    raw = bytearray(args.raw.read_bytes())
    if len(raw) < HEADER_SIZE:
        raise ValueError(f"Raw slot binary too small ({len(raw)} B)")

    slot_syms, _ = _parse_elf32(args.slot_elf)
    capacity = slot_syms["__slot_length__"]
    if len(raw) > capacity:
        raise ValueError(f"Slot image {len(raw)} B exceeds slot capacity {capacity} B")

    magic, abi_ver, slot_id, _, _, wear, _, sym_count, *_ = struct.unpack_from(
        HEADER_FMT, raw, 0
    )
    if magic != MODULE_SLOT_MAGIC:
        raise ValueError(f"Unexpected magic 0x{magic:08X}")
    if abi_ver != MODULE_SLOT_ABI_VERSION or slot_id != args.slot_id:
        raise ValueError(f"Unexpected ABI/slot_id: {abi_ver}/{slot_id}")
    if wear != b"\xff" * 8:
        raise ValueError("The wear field must be left erased in the file")

    fw_build_id = compute_fw_build_id(args.fw_elf)
    data_offset = slot_syms["__slot_data_offset__"]
    data_size = slot_syms["__slot_data_size__"]
    bss_size = slot_syms["__slot_bss_size__"]
    # The firmware refuses to load such an image
    if data_offset + data_size > len(raw):
        raise ValueError(
            f".data ends at {data_offset + data_size}, after the image ({len(raw)} B)"
        )

    def pack(crc):
        struct.pack_into(
            HEADER_FMT,
            raw,
            0,
            magic,
            abi_ver,
            slot_id,
            len(raw),
            crc,
            wear,
            fw_build_id,
            sym_count,
            slot_syms["__slot_origin__"],
            slot_syms["__slot_ram__"],
            data_offset,
            data_size,
            bss_size,
        )

    pack(0)
    payload_crc32 = zlib.crc32(raw[CRC_START:]) & 0xFFFFFFFF
    pack(payload_crc32)

    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(raw)
    print(
        f"\tSLOT\t{args.out}: {len(raw)} B / {capacity} B "
        f"({sym_count} syms, {data_size}+{bss_size} B RAM, "
        f"build 0x{fw_build_id:08X}, crc 0x{payload_crc32:08X})"
    )


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_ext = sub.add_parser("externs")
    p_ext.add_argument("--archive", type=pathlib.Path, required=True)
    p_ext.add_argument("--nm", required=True)
    p_ext.add_argument("--out", type=pathlib.Path, required=True)
    p_ext.set_defaults(func=cmd_externs)

    p_meta = sub.add_parser("meta")
    p_meta.add_argument("--root", type=pathlib.Path, required=True)
    p_meta.add_argument("--csv", type=pathlib.Path, required=True)
    p_meta.add_argument("--group", required=True)
    p_meta.add_argument("--slot-id", type=int, required=True)
    p_meta.add_argument(
        "--extra",
        default="",
        help="functions to export besides the API, comma-separated",
    )
    p_meta.add_argument("--out", type=pathlib.Path, required=True)
    p_meta.set_defaults(func=cmd_meta)

    p_stamp = sub.add_parser("stamp")
    p_stamp.add_argument("--raw", type=pathlib.Path, required=True)
    p_stamp.add_argument("--fw-elf", type=pathlib.Path, required=True)
    p_stamp.add_argument("--slot-id", type=int, required=True)
    p_stamp.add_argument("--slot-elf", type=pathlib.Path, required=True)
    p_stamp.add_argument("--out", type=pathlib.Path, required=True)
    p_stamp.set_defaults(func=cmd_stamp)

    args = parser.parse_args(argv)
    args.func(args)
    return 0


if __name__ == "__main__":
    sys.exit(main())
