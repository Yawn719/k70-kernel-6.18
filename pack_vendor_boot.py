#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Pack Vermeer board data into an unsigned Android vendor_boot v4 image."""
import argparse
import ctypes
import hashlib
import os
from pathlib import Path
import stat
import struct
import subprocess
import tempfile

from prepare_init_boot import align, archive_entry, LZ4_LEGACY

PAGE = 4096
LIMIT = 96 << 20
ENTRY = struct.Struct("<III32s16I")
PROP = b"xiaomi,vermeer-kernel-dtb"
LIBFDT_SOURCES = ("fdt", "fdt_ro", "fdt_rw", "fdt_wip", "fdt_empty_tree", "fdt_sw")


def in_tree_fdt():
    # Hosts may not ship libfdt.so.1; build the in-tree copy once per source hash.
    libdir = Path(__file__).resolve().parent / "scripts/dtc/libfdt"
    sources = [libdir / f"{name}.c" for name in LIBFDT_SOURCES]
    digest = hashlib.sha256()
    for path in (*sources, libdir / "libfdt.h", libdir / "libfdt_env.h",
                 libdir / "fdt.h", libdir / "libfdt_internal.h"):
        digest.update(path.read_bytes())
    target = Path(tempfile.gettempdir()) / f"vermeer-libfdt-{digest.hexdigest()[:16]}.so"
    if not target.exists():
        temp = target.with_name(f"{target.name}.{os.getpid()}")
        try:
            subprocess.run(["cc", "-shared", "-fPIC", "-O2", f"-I{libdir}",
                            *map(str, sources), "-o", str(temp)], check=True)
            os.replace(temp, target)
        finally:
            temp.unlink(missing_ok=True)
    return target


def load_fdt():
    for name in ("libfdt.so.1", "libfdt.so"):
        try:
            fdt = ctypes.CDLL(name)
            break
        except OSError:
            pass
    else:
        fdt = ctypes.CDLL(str(in_tree_fdt()))
    fdt.fdt_getprop.restype = ctypes.c_void_p
    try:
        fdt.fdt_setprop
    except AttributeError:
        # Newer libfdt makes fdt_setprop an inline wrapper around this symbol.
        namelen = fdt.fdt_setprop_namelen
        fdt.fdt_setprop = lambda blob, node, name, val, size: namelen(
            blob, node, name, len(name), val, size)
    return fdt


FDT = load_fdt()


def unpack(data):
    if (len(data) < PAGE or data[:8] != b"VNDRBOOT" or
            struct.unpack_from("<II", data, 8) != (4, PAGE)):
        raise ValueError("Expected vendor_boot v4 with 4096-byte pages")
    size, = struct.unpack_from("<I", data, 24)
    header, dtbs, _, table, count, width, config = struct.unpack_from("<IIQIIII", data, 2096)
    if header != 2128 or not count or width != ENTRY.size or table != count * width:
        raise ValueError("Invalid vendor ramdisk table")
    parts = [bytearray(data[:PAGE])]
    pos = PAGE
    for length in (size, dtbs, table, config):
        if pos + length > len(data):
            raise ValueError("Truncated vendor_boot")
        parts.append(data[pos:pos + length])
        pos += align(length, PAGE)
    if not dtbs or not size:
        raise ValueError("Missing vendor DTBs or ramdisk")
    for length, offset, kind, name, *_ in ENTRY.iter_unpack(parts[3]):
        if not length or offset + length > size:
            raise ValueError("Invalid vendor ramdisk range")
        if parts[1][offset:offset + 4] != LZ4_LEGACY:
            raise ValueError("Expected legacy LZ4 vendor ramdisks")
    return parts


def trees(data):
    pos = 0
    while pos < len(data):
        if len(data) - pos < 40:
            raise ValueError("Truncated DTB header")
        magic, length = struct.unpack_from(">II", data, pos)
        if magic != 0xd00dfeed or not 40 <= length <= len(data) - pos:
            raise ValueError("Expected concatenated DTBs")
        tree = data[pos:pos + length]
        if FDT.fdt_check_full(tree, ctypes.c_size_t(length)):
            raise ValueError("Invalid flattened tree")
        yield tree
        pos += length


def boot_dtb(path, rom_layout):
    dtb = path.read_bytes()
    if not rom_layout:
        return dtb
    # Official init reads fstab.qcom and injects mi_product before mi_ext.
    # An active DT fstab takes precedence over the ramdisk list.
    buf = ctypes.create_string_buffer(dtb)
    node = FDT.fdt_path_offset(buf, b"/firmware/android/fstab")
    if node < 0 or FDT.fdt_del_node(buf, node) or FDT.fdt_pack(buf):
        raise ValueError("Failed to select the OTA ramdisk fstab")
    size, = struct.unpack_from(">I", buf, 4)
    return buf.raw[:size]


def board_tree(tree, dtb):
    # ABL still selects the original SKU and resolves the stock DTBO symbols.
    if all(FDT.fdt_node_check_compatible(tree, 0, compat)
           for compat in (b"qcom,kalama", b"qcom,kalamap")):
        raise ValueError("Expected a Kalama board tree")
    if FDT.fdt_getprop(tree, 0, PROP, None):
        raise ValueError("Already a Vermeer vendor_boot")
    buf = ctypes.create_string_buffer(len(tree) + len(dtb) + PAGE)
    if (FDT.fdt_open_into(tree, buf, len(buf)) or
            FDT.fdt_setprop(buf, 0, PROP, dtb, len(dtb)) or FDT.fdt_pack(buf)):
        raise ValueError("Cannot attach Vermeer DTB")
    size, = struct.unpack_from(">I", buf, 4)
    if size > 2 << 20:
        raise ValueError("Board DTB exceeds arm64 limit")
    return buf.raw[:size]


RECOVERY = Path(__file__).resolve().parent / "vendor/xiaomi/vermeer/recovery"
RECOVERY_FILES = {name: RECOVERY / name for name in (
    "vermeer-keymint.xml", "vermeer-skyward.rc", "vermeer-skyward.sh", "vermeer-ota.sh",
)}
# Non-executable in the shared ramdisk. Only Skyward stages a runnable copy.
RECOVERY_FILES["vermeer-boot-busybox"] = RECOVERY.parent / "anykernel/tools/busybox"


def fragment(overlay):
    if (not 4096 <= len(overlay) <= 32 << 20 or len(overlay) % PAGE or
            overlay[1024:1028] != b"\xe2\xe1\xf5\xe0"):
        raise ValueError("Expected an EROFS image fitting ram15")
    cpio = bytearray()
    archive_entry(b"vermeer-overlay.erofs", overlay, stat.S_IFREG | 0o400, 1).append_to(cpio)
    for inode, (name, source) in enumerate(RECOVERY_FILES.items(), 2):
        archive_entry(name.encode(), source.read_bytes(),
                      stat.S_IFREG | 0o644, inode).append_to(cpio)
    archive_entry(b"TRAILER!!!", b"", 0, len(RECOVERY_FILES) + 2).append_to(cpio)
    return subprocess.run(["lz4", "-l", "-qc"], input=cpio, check=True,
                          stdout=subprocess.PIPE).stdout


def pack(base, dtb, overlay):
    header, ramdisk, dtbs, table, config = unpack(base)
    if (len(dtb) > 240 << 10 or list(trees(dtb)) != [dtb] or
            FDT.fdt_node_check_compatible(dtb, 0, b"xiaomi,vermeer")):
        raise ValueError("Expected a single Vermeer DTB up to 240 KiB")
    if any(row[3].rstrip(b"\0") == b"vermeer" for row in ENTRY.iter_unpack(table)):
        raise ValueError("Duplicate vermeer fragment")
    dtbs = b"".join(board_tree(tree, dtb) for tree in trees(dtbs))
    extra = fragment(overlay)
    table += ENTRY.pack(len(extra), len(ramdisk), 1, b"vermeer", *([0] * 16))
    ramdisk += extra
    struct.pack_into("<I", header, 24, len(ramdisk))
    struct.pack_into("<I", header, 2100, len(dtbs))
    struct.pack_into("<II", header, 2112, len(table), len(table) // ENTRY.size)
    # Discard the old AVB signature. It cannot authenticate a new image.
    result = b"".join(part + bytes(-len(part) % PAGE)
                      for part in (header, ramdisk, dtbs, table, config))
    if len(result) > LIMIT:
        raise ValueError("vendor_boot exceeds 96 MiB")
    return result.ljust(LIMIT, b"\0")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rom-layout", action="store_true")
    for name in ("base", "dtb", "overlay", "output"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    if args.output.resolve() == args.base.resolve():
        parser.error("Use a separate output for vendor_boot")
    args.output.write_bytes(pack(args.base.read_bytes(), boot_dtb(args.dtb, args.rom_layout),
                                 args.overlay.read_bytes()))
