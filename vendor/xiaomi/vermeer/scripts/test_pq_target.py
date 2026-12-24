# SPDX-License-Identifier: GPL-2.0-only
"""Vermeer PQ scanout and optional OS4 system_ext input."""
import hashlib
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import overlay


class PQTargetTest(unittest.TestCase):
    def test_optional_input_and_exact_program_headers(self):
        with tempfile.TemporaryDirectory() as tmp:
            image = Path(tmp) / "vendor.img"
            source = image.with_name(overlay.SF_NAME)
            self.assertIsNone(overlay.pq_surfaceflinger(image))
            data = bytearray(0xcf1000)
            source.write_bytes(data)
            with self.assertRaisesRegex(ValueError, "system_ext"):
                overlay.pq_surfaceflinger(image)
            # Simulate only the supported RX header, patch site and page tail.
            struct.pack_into("<IIQ", data, 176, 1, 5, 0x37d000)
            struct.pack_into("<QQ", data, 208, 0x973630, 0x973630)
            struct.pack_into("<I", data, 0x5dd2dc, 0xd10043a8)
            source.write_bytes(data)
            original = hashlib.sha256(data).hexdigest()
            code = bytes(range(92))
            struct.pack_into("<QQ", data, 208, 0x97385c, 0x97385c)
            struct.pack_into("<I", data, 0x5dd2dc, 0x141c4d49)
            data[0xcf0800:0xcf085c] = code
            with patch.object(overlay, "SF_STOCK", original), patch.object(overlay, "pq_code", return_value=code):
                with self.assertRaisesRegex(ValueError, "target code"):
                    overlay.pq_surfaceflinger(image)
                with patch.object(overlay, "SF_PQ", hashlib.sha256(data).hexdigest()):
                    self.assertEqual(overlay.pq_surfaceflinger(image), data)
                self.assertEqual(hashlib.sha256(source.read_bytes()).hexdigest(), original)

    def test_plane_formats(self):
        dpu = overlay.BOARD.parents[2] / "drivers/gpu/drm/msm/disp/dpu1"
        src = (dpu / "dpu_plane.c").read_text()
        begin = src.index("if (vermeer_dpu_ab30(")
        extend = src[begin:src.index("pdpu = drmm_universal_plane_alloc", begin)]
        header = (dpu / "dpu_formats.h").read_text()
        begin = header.index("static inline bool dpu_find_format(")
        find = header[begin:header.index("\n}", begin) + 2]
        compressed = src.split("qcom_compressed_supported_formats[] = {")[1].split("};")[0]
        self.assertNotIn("DRM_FORMAT_ABGR2101010", compressed)
        code = r"""
#include <assert.h>
#include <stdbool.h>
#include <string.h>
typedef unsigned int u32;
#define DRM_FORMAT_ARGB2101010 1
#define DRM_FORMAT_ABGR2101010 2
#define ARRAY_SIZE(x) (sizeof(x) / sizeof(*(x)))
#define vermeer_dpu_ab30(dev) board
""" + find + r"""
static void check(bool board, const u32 *format_list, unsigned num_formats, bool add)
{
    const u32 *original = format_list;
    unsigned n = num_formats;
    u32 formats[64];
    """ + extend + r"""
    assert(num_formats == n + add);
    assert(!memcmp(original, format_list, n * sizeof(u32)));
    if (add)
        assert(format_list[n] == DRM_FORMAT_ABGR2101010);
}
int main(void)
{
    const u32 formats[64] = {3, 1};
    check(false, formats, 2, false);
    check(true, formats, 1, false);
    check(true, formats, 2, true);
    check(true, formats, 64, false);
    check(true, (u32[]){1, 2}, 2, false);
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "plane"
            subprocess.run(["cc", "-Wall", "-Werror", "-x", "c", "-", "-o", exe],
                           input=code, text=True, check=True)
            subprocess.run([exe], check=True)
