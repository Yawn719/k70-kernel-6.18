# SPDX-License-Identifier: GPL-2.0-only
"""Host tests for OS4.0.2.0 HDR10+ cross-process metadata and Composer3 HDR caps."""
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import hdr_recording
import overlay


def _overlay_file(path):
    tools = overlay.ASSETS.parent / "tools/erofs"
    return subprocess.check_output(
        [tools / "bin/dump.erofs", "--cat", f"--path=/{path}",
         overlay.ASSETS / "vendor-overlay.erofs"],
        env=dict(os.environ, LD_LIBRARY_PATH=str(tools / "lib")),
    )


def _changed_offsets(original, patched):
    return {i for i, (a, b) in enumerate(zip(original, patched, strict=True)) if a != b}


def _patch_byte_set(patches):
    covered = set()
    for va, words in patches:
        off = va - 0x1000
        covered.update(range(off, off + len(words) * 4))
    return covered


class HdrRecordingTest(unittest.TestCase):
    def test_meta_fd_layout_bounds(self):
        self.assertGreaterEqual(hdr_recording.COLOR_METADATA_OFFSET, 0x160)
        self.assertEqual(
            hdr_recording.COLOR_METADATA_OFFSET + 4 + hdr_recording.COLOR_METADATA_SIZE,
            hdr_recording.SMPTE2094_40_OFFSET,
        )
        self.assertEqual(
            hdr_recording.SMPTE2094_40_OFFSET + 8 + hdr_recording.SMPTE2094_40_MAX_LEN,
            0x1000,
        )
        self.assertEqual(hdr_recording.COLOR_METADATA_MAGIC.to_bytes(4, "big"), b"CMD1")
        self.assertEqual(hdr_recording.SMPTE2094_40_MAGIC.to_bytes(4, "big"), b"4094")

    def test_mapper4_hdr_metadata_patch(self):
        original = _overlay_file(hdr_recording.MAPPER4_LIB)
        patched = hdr_recording.patch_mapper4_hdr(original)
        self.assertEqual(hashlib.sha256(original).hexdigest(), hdr_recording.MAPPER4_STOCK_SHA256)
        self.assertEqual(hashlib.sha256(patched).hexdigest(), hdr_recording.MAPPER4_HDR_SHA256)
        self.assertTrue(
            _changed_offsets(original, patched) <= _patch_byte_set(hdr_recording.MAPPER4_PATCHES)
        )
        # get(10001) passes handle (x21) instead of buffer_id (x20).
        self.assertEqual(struct.unpack_from("<I", patched, 0x1675c - 0x1000)[0], 0xaa1503e0)
        # get(21) continuation branches past _ZdlPv (0x168d8) to 0x168fc.
        self.assertEqual(struct.unpack_from("<I", patched, 0x16618 - 0x1000)[0], 0x140000b9)
        # Shared barriers: dmb ishld in readers, dmb ishst in writers.
        self.assertEqual(struct.unpack_from("<I", patched, 0x15b7c - 0x1000)[0], 0xd50339bf)
        self.assertEqual(struct.unpack_from("<I", patched, 0x1733c - 0x1000)[0], 0xd50339bf)
        self.assertEqual(struct.unpack_from("<I", patched, 0x167a4 - 0x1000)[0], 0xd5033abf)
        self.assertEqual(struct.unpack_from("<I", patched, 0x1ba54 - 0x1000)[0], 0xd5033abf)
        self.assertEqual(struct.unpack_from("<I", patched, 0x1ba68 - 0x1000)[0], 0xd5033abf)
        for invalid in (patched, original[:-1], b""):
            with self.assertRaises(ValueError):
                hdr_recording.patch_mapper4_hdr(invalid)

    def test_mapper5_smpte2094_40_patch(self):
        original = _overlay_file(hdr_recording.MAPPER5_LIB)
        patched = hdr_recording.patch_mapper5_hdr(original)
        self.assertEqual(hashlib.sha256(original).hexdigest(), hdr_recording.MAPPER5_STOCK_SHA256)
        self.assertEqual(hashlib.sha256(patched).hexdigest(), hdr_recording.MAPPER5_HDR_SHA256)
        self.assertTrue(
            _changed_offsets(original, patched) <= _patch_byte_set(hdr_recording.MAPPER5_PATCHES)
        )
        # Duplicate tail redirect 0x56d88 -> 0x55768 must match the original bytes verbatim.
        self.assertEqual(
            original[0x55768 - 0x1000:0x55768 - 0x1000 + 100],
            original[0x56d88 - 0x1000:0x56d88 - 0x1000 + 100],
        )
        # get(21) branches to 0x2e688 (skipping _ZdlPv at 0x2ef9c) and uses dmb ishld.
        self.assertEqual(struct.unpack_from("<I", patched, 0x2eb80 - 0x1000)[0], 0x17fffec2)
        self.assertEqual(struct.unpack_from("<I", patched, 0x56da4 - 0x1000)[0], 0xd50339bf)
        for invalid in (patched, original[:-1], b""):
            with self.assertRaises(ValueError):
                hdr_recording.patch_mapper5_hdr(invalid)

    def test_composer3_hdr_capabilities_patch(self):
        pre = overlay.BOARD / "prebuilts/composer3-service"
        original = pre.read_bytes()
        patched = hdr_recording.patch_composer3_hdr(original)
        self.assertEqual(hdr_recording.COMPOSER3_STOCK_SHA256, overlay.COMPOSER3_SHA256)
        self.assertEqual(hashlib.sha256(original).hexdigest(), hdr_recording.COMPOSER3_STOCK_SHA256)
        self.assertEqual(hashlib.sha256(patched).hexdigest(), hdr_recording.COMPOSER3_HDR_SHA256)
        self.assertTrue(
            _changed_offsets(original, patched) <= _patch_byte_set(hdr_recording.COMPOSER3_PATCHES)
        )
        # Keep stock ADRP to 0xd000 (luminance table at 0xda68) and {HDR10=2, HLG=3, HDR10_PLUS=4}.
        self.assertEqual(struct.unpack_from("<I", patched, 0x2c67c - 0x1000)[0], 0xb0ffff09)
        self.assertEqual(struct.unpack_from("<3I", patched, 0x2c6b8 - 0x1000), (2, 3, 4))
        # Both duplicate UNSUPPORTED stubs jump to 0x2c538.
        self.assertEqual(struct.unpack_from("<I", patched, 0x2c678 - 0x1000)[0], 0x17ffffb0)
        self.assertEqual(struct.unpack_from("<I", patched, 0x2c6a0 - 0x1000)[0], 0x17ffffa6)
        # Prebuilt file itself remains untouched.
        self.assertEqual(hashlib.sha256(pre.read_bytes()).hexdigest(), overlay.COMPOSER3_SHA256)
        for invalid in (patched, original[:-1], b""):
            with self.assertRaises(ValueError):
                hdr_recording.patch_composer3_hdr(invalid)

    def test_chi_selector_4k_hdr10p_p010_patch(self):
        off = hdr_recording.CHI_SELECTOR_4K_HDR10P_LINK19_FMT_OFF
        original = bytearray(off + 16)
        struct.pack_into("<I", original, off, hdr_recording.CAMX_FMT_UBWCTP10)
        expected = bytearray(original)
        struct.pack_into("<I", expected, off, hdr_recording.CAMX_FMT_P010)
        with patch.object(hdr_recording, "CHI_SELECTOR_STOCK_SHA256", hashlib.sha256(original).hexdigest()), \
             patch.object(hdr_recording, "CHI_SELECTOR_HDR_SHA256", hashlib.sha256(expected).hexdigest()):
            self.assertEqual(hdr_recording.patch_chi_selector_hdr(bytes(original)), bytes(expected))
            for invalid in (bytes(expected), bytes(original[:-1]), b""):
                with self.assertRaises(ValueError):
                    hdr_recording.patch_chi_selector_hdr(invalid)
            with patch.object(hdr_recording, "CHI_SELECTOR_HDR_SHA256", "unexpected"):
                with self.assertRaises(ValueError):
                    hdr_recording.patch_chi_selector_hdr(bytes(original))
        wrong_fmt = bytearray(original)
        struct.pack_into("<I", wrong_fmt, off, 3)
        with patch.object(hdr_recording, "CHI_SELECTOR_STOCK_SHA256", hashlib.sha256(wrong_fmt).hexdigest()):
            with self.assertRaises(ValueError):
                hdr_recording.patch_chi_selector_hdr(bytes(wrong_fmt))

    def test_chi_selector_input(self):
        with tempfile.TemporaryDirectory() as tmp:
            vendor = Path(tmp) / "vendor.img"
            self.assertIsNone(hdr_recording.chi_selector_input(vendor))
            odm = vendor.with_name("odm.img")
            odm.touch()
            with patch.object(hdr_recording, "read_chi_selector", return_value=b"from odm") as read:
                self.assertEqual(hdr_recording.chi_selector_input(vendor), b"from odm")
                vendor.with_name(hdr_recording.CHI_SELECTOR_LIB).write_bytes(b"cached OTA")
                self.assertEqual(hdr_recording.chi_selector_input(vendor), b"cached OTA")
                read.assert_called_once_with(odm)


if __name__ == "__main__":
    unittest.main()
