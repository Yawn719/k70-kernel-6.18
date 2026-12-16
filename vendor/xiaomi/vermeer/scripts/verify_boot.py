# SPDX-License-Identifier: GPL-2.0-only
"""Round-trip checks for Vermeer boot artifacts, without a connected phone."""
import argparse
import ctypes
from pathlib import Path
import struct
import subprocess

from pack_vendor_boot import ENTRY, FDT, LIMIT, PAGE, PROP, trees, unpack
from prepare_init_boot import align, decompress, parse_cpio


def canonical(blob):
    # libfdt can leave unused strings after deleting a property.
    return subprocess.check_output(["dtc", "-qqq", "-I", "dtb", "-O", "dtb", "-s"],
                                   input=blob)


def verify_vendor(base, result, dtb, overlay):
    original, ramdisk, dtbs, table, config = unpack(base)
    header, new_ramdisk, new_dtbs, new_table, new_config = unpack(result)
    end = PAGE + sum(align(len(part), PAGE)
                     for part in (new_ramdisk, new_dtbs, new_table)) + len(new_config)
    if len(result) != LIMIT or result.count(0, end) != LIMIT - end:
        raise ValueError("Invalid vendor_boot partition size or padding")
    for pos, length in ((24, 4), (2100, 4), (2112, 8)):
        header[pos:pos + length] = original[pos:pos + length]
    if (header != original or new_config != config or new_table[:-ENTRY.size] != table or
            not new_ramdisk.startswith(ramdisk)):
        raise ValueError("Original vendor_boot data changed")
    size, offset, kind, name, *ids = ENTRY.unpack(new_table[-ENTRY.size:])
    if (offset != len(ramdisk) or size + offset != len(new_ramdisk) or
            kind != 1 or name.rstrip(b"\0") != b"vermeer" or any(ids)):
        raise ValueError("Invalid platform fragment")
    files, _ = parse_cpio(decompress(new_ramdisk[offset:]))
    if files[b"vermeer-overlay.erofs"].body != overlay:
        raise ValueError("Wrong vendor overlay")
    for old, new in zip(trees(dtbs), trees(new_dtbs), strict=True):
        length = ctypes.c_int()
        ptr = FDT.fdt_getprop(new, 0, PROP, ctypes.byref(length))
        if not ptr or length.value != len(dtb) or ctypes.string_at(ptr, len(dtb)) != dtb:
            raise ValueError("Wrong board DTB payload")
        buf = ctypes.create_string_buffer(new)
        if FDT.fdt_delprop(buf, 0, PROP) or canonical(buf.raw) != canonical(old):
            raise ValueError("Board tree changed beyond the Vermeer property")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("out", type=Path)
    parser.add_argument("dtb", type=Path)
    parser.add_argument("overlay", type=Path)
    parser.add_argument("--base", type=Path)
    parser.add_argument("--boot-size", type=int, required=True)
    args = parser.parse_args()
    boot = (args.out / "boot.img").read_bytes()
    kernel = (args.out / "arch/arm64/boot/Image").read_bytes()
    if (boot[:8] != b"ANDROID!" or struct.unpack_from("<II", boot, 8) != (len(kernel), 0)
            or len(boot) != args.boot_size or len(boot) % PAGE
            or boot.count(0, PAGE + len(kernel)) != len(boot) - PAGE - len(kernel)
            or boot[PAGE:PAGE + len(kernel)] != kernel):
        raise ValueError("Invalid boot size, kernel payload or zero padding")
    dtb, overlay = args.dtb.read_bytes(), args.overlay.read_bytes()
    if (dtb in kernel, overlay in kernel) != (not args.base, not args.base):
        raise ValueError("Wrong embedded assets for this boot mode")
    if args.base:
        verify_vendor(args.base.read_bytes(), (args.out / "vendor_boot.img").read_bytes(),
                      dtb, overlay)
    print("Verified Vermeer boot layout and board assets")


if __name__ == "__main__":
    main()
