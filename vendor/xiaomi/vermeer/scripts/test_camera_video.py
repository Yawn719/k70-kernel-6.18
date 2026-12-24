# SPDX-License-Identifier: GPL-2.0-only
import hashlib
import os
import struct
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from overlay import configure_camera_preview
from camera_compat import (OFFLINEPOSTPROC_LIB, SUPERNIGHT_DISABLED, SUPERNIGHT_MASK, WIDE_FIXED,
                           WIDE_MODES, allow_hdr_video, OS402, QNN_LIB, SNPE_SPIN_STORES,
                           STREAM_CONFIG, disable_snpe_spin, fix_hdr_cleanup,
                           fix_offlinepostproc_supernight, offlinepostproc_input,
                           preserve_video_stabilization, qnn_input, stream_input,
                           use_sat_yuv_hdr)


class VideoTest(unittest.TestCase):
    @staticmethod
    def read_asset(name):
        root = Path(__file__).resolve().parents[4]
        tools = root / 'tools/erofs'
        return subprocess.check_output(
            [tools / 'bin/dump.erofs', '--cat', f'--path=/{name}',
             root / 'vermeer-assets/vendor-overlay.erofs'],
            env=dict(os.environ, LD_LIBRARY_PATH=str(tools / 'lib')))

    def test_camera_preview(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "camxoverridesettings.txt"
            front = "VideoHdrAvailableConfigurationsForFontCamera=001:1080P@30|001:1080P@60\n"
            base = ("isFrontVHdrSupported=TRUE\nVideoHdrAvailableConfigurations=001:4K@30\n"
                    "#Enable earlyPCR\nnumPCRsBeforeStreamOn=1\n"
                    "enablePreviewFusion=TRUE\nmultiCameraEnable=TRUE\n") + SUPERNIGHT_MASK + "\n" + WIDE_MODES + "\n" + front
            path.write_text(base)
            configure_camera_preview(path, OS402 + "\n")
            self.assertEqual(path.read_text(),
                             base.replace(SUPERNIGHT_MASK, SUPERNIGHT_DISABLED)
                                 .replace(WIDE_MODES, WIDE_FIXED)
                                 .replace(front, ""))
            path.write_text(base)
            configure_camera_preview(path, OS402 + ".other\n")
            self.assertEqual(path.read_text(), base.replace("On=1", "On=3"))
            for invalid in ("", base * 2, base + front, base.replace(front, ""), base.replace("=1", "=3"),
                            base.replace("enablePreviewFusion=TRUE\n", ""),
                            base.replace(WIDE_MODES, WIDE_FIXED), base + WIDE_MODES,
                            base.replace(SUPERNIGHT_MASK, SUPERNIGHT_DISABLED),
                            base.replace(SUPERNIGHT_MASK + "\n", ""),
                            base + SUPERNIGHT_MASK + "\n",
                            base + "enablePreviewFusion=FALSE\n"):
                path.write_text(invalid)
                with self.assertRaises(ValueError):
                    configure_camera_preview(path, OS402)

    def test_hdr_allocator(self):
        original = self.read_asset('allocator-service')
        fixed = allow_hdr_video(original)
        self.assertEqual(len(fixed), len(original))
        # Decode the two PC-relative LDR literals and the AND immediate from
        # the pinned AArch64 predicate. .text has a 4 KiB VA/file delta.
        def literal(offset):
            insn, = struct.unpack_from("<I", fixed, offset)
            self.assertEqual(insn & 0xff00001f, 0x5800000b)
            delta = ((insn >> 5) & 0x7ffff) - 0x80000
            return struct.unpack_from("<Q", fixed, offset + 4096 + delta * 4)[0]

        camera, playback = literal(0x18704), literal(0x18710)
        self.assertEqual((camera, playback), (0x10000040430322, 0x10000020410300))
        mask, = struct.unpack_from("<I", fixed, 0x1870c)
        self.assertEqual(mask, 0x9274f94a)  # and x10, x10, #~0x800
        allowed = {camera, playback, 0x10000020410b00}
        for usage in allowed:
            for bit in range(64):
                candidate = usage ^ (1 << bit)
                self.assertEqual(candidate == camera or (candidate & ~0x800) == playback,
                                 candidate in allowed)
        # Protected requests branch past the predicate in both entry points.
        self.assertEqual(struct.unpack_from("<I", fixed, 0x18684)[0], 0x3770053b)
        self.assertEqual(fixed[0x19058:0x1905c], original[0x19058:0x1905c])
        for bad in (fixed, original[:-1], original + b'x'):
            with self.assertRaises(ValueError):
                allow_hdr_video(bad)
        with patch('camera_compat.P010_SHA256', 'invalid'):
            with self.assertRaises(ValueError):
                allow_hdr_video(original)

    def test_linear_camera_buffers(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'qc2'
            subprocess.run(['c++', '-std=c++17', '-O2', '-pthread', '-fno-builtin',
                            Path(__file__).with_name('test_qc2.cpp'), '-ldl', '-o', exe], check=True)
            subprocess.run([exe], check=True)

    def test_opencl_mfsr_adapter(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'opencl_mfsr_test'
            subprocess.run(['cc', '-std=c11', '-O2', '-Wall', '-Werror', '-pthread',
                            Path(__file__).with_name('test_opencl_mfsr.c'), '-o', exe], check=True)
            subprocess.run([exe], check=True, timeout=15)

    def test_sat_yuv_hdr(self):
        sat = b'"Signature": "Sat", "FeatureMask" : 502, "StreamConfig": []'
        other = b'"Signature": "Front", "FeatureMask" : 146, "StreamConfig": []'
        source = sat + other
        expected = sat.replace(b'502', str(502 & ~0x80).encode()) + other
        with patch('camera_compat.STREAM_SHA256', hashlib.sha256(source).hexdigest()), \
             patch('camera_compat.YUV_HDR_SHA256', hashlib.sha256(expected).hexdigest()):
            self.assertEqual(use_sat_yuv_hdr(source), expected)
            for invalid in (source[:-1], expected, b''):
                with self.assertRaises(ValueError):
                    use_sat_yuv_hdr(invalid)
            with patch('camera_compat.YUV_HDR_SHA256', 'wrong'):
                with self.assertRaises(ValueError):
                    use_sat_yuv_hdr(source)
        for invalid in (sat + sat, other):
            with patch('camera_compat.STREAM_SHA256', hashlib.sha256(invalid).hexdigest()):
                with self.assertRaises(ValueError):
                    use_sat_yuv_hdr(invalid)

    def test_sat_stream_input(self):
        with tempfile.TemporaryDirectory() as tmp:
            vendor = Path(tmp) / 'vendor.img'
            self.assertIsNone(stream_input(vendor))
            odm = vendor.with_name('odm.img')
            odm.touch()
            with patch('camera_compat.read_stream_config', return_value=b'from odm') as read:
                self.assertEqual(stream_input(vendor), b'from odm')
                vendor.with_name(STREAM_CONFIG).write_bytes(b'cached OTA')
                self.assertEqual(stream_input(vendor), b'cached OTA')
                read.assert_called_once_with(odm)

    def test_hdr_cleanup(self):
        offset = 0x5568
        # Keep the original valid-handle branch and the shared unlock.
        # The real library has another MOV with a different LDAXRB base
        # and an earlier unlock on the handle reopen path.
        prefix = (bytes.fromhex('41020054 e8030032 c9fe5f08') + bytes(offset - 16) +
                  bytes.fromhex('41020054'))
        suffix = (bytes.fromhex('a9fe5f08') + bytes(0x55a8 - offset - 8) +
                  bytes.fromhex('bffe9f08 600a40f9 b7080094 bffe9f08'))
        original = prefix + bytes.fromhex('e8030032') + suffix
        branch = (0x14000000 | ((0x55b4 - offset) // 4)).to_bytes(4, 'little')
        fixed = prefix + branch + suffix
        with patch('camera_compat.QNN_SHA256', hashlib.sha256(original).hexdigest()), \
             patch('camera_compat.QNN_FIXED_SHA256', hashlib.sha256(fixed).hexdigest()):
            self.assertEqual(fix_hdr_cleanup(original), fixed)
            for invalid in (original[:-1], fixed, b''):
                with self.assertRaises(ValueError):
                    fix_hdr_cleanup(invalid)
            with patch('camera_compat.QNN_FIXED_SHA256', 'unexpected'):
                with self.assertRaises(ValueError):
                    fix_hdr_cleanup(original)

    def test_hdr_input(self):
        with tempfile.TemporaryDirectory() as tmp:
            vendor = Path(tmp) / 'vendor.img'
            self.assertIsNone(qnn_input(vendor))
            odm = vendor.with_name('odm.img')
            odm.touch()
            with patch('camera_compat.read_qnn', return_value=b'from odm') as read:
                self.assertEqual(qnn_input(vendor), b'from odm')
                vendor.with_name(QNN_LIB).write_bytes(b'cached OTA')
                self.assertEqual(qnn_input(vendor), b'cached OTA')
                read.assert_called_once_with(odm)

    def test_offlinepostproc_supernight(self):
        prefix = bytes(0xb984) + bytes.fromhex('a8035ef8 480800b4')
        suffix = bytes.fromhex('480000f0 08d541f9 a9021a2a') + b'tail'
        original = prefix + bytes.fromhex('15014039') + suffix
        fixed = prefix + bytes.fromhex('f5031f2a') + suffix
        with patch('camera_compat.OFFLINEPOSTPROC_SHA256', hashlib.sha256(original).hexdigest()), \
             patch('camera_compat.OFFLINEPOSTPROC_FIXED_SHA256', hashlib.sha256(fixed).hexdigest()):
            self.assertEqual(fix_offlinepostproc_supernight(original), fixed)
            for invalid in (original[:-1], fixed, b''):
                with self.assertRaises(ValueError):
                    fix_offlinepostproc_supernight(invalid)
            with patch('camera_compat.OFFLINEPOSTPROC_FIXED_SHA256', 'unexpected'):
                with self.assertRaises(ValueError):
                    fix_offlinepostproc_supernight(original)
        dup = original + original
        with patch('camera_compat.OFFLINEPOSTPROC_SHA256', hashlib.sha256(dup).hexdigest()):
            with self.assertRaises(ValueError):
                fix_offlinepostproc_supernight(dup)

    def test_offlinepostproc_input(self):
        with tempfile.TemporaryDirectory() as tmp:
            vendor = Path(tmp) / 'vendor.img'
            self.assertIsNone(offlinepostproc_input(vendor))
            odm = vendor.with_name('odm.img')
            odm.touch()
            with patch('camera_compat.read_offlinepostproc', return_value=b'from odm') as read:
                self.assertEqual(offlinepostproc_input(vendor), b'from odm')
                vendor.with_name(OFFLINEPOSTPROC_LIB).write_bytes(b'cached OTA')
                self.assertEqual(offlinepostproc_input(vendor), b'cached OTA')
                read.assert_called_once_with(odm)

    def test_preserve_stabilization(self):
        original = self.read_asset('camera.xiaomi.so')
        result = preserve_video_stabilization(original)
        self.assertEqual(result[:0x19de8c], original[:0x19de8c])
        self.assertEqual(result[0x19debc:], original[0x19debc:])
        self.assertEqual(struct.unpack_from('<I', result, 0x19deb4)[0], 0x52900097)
        for invalid in (original[:-1], result, b''):
            with self.assertRaises(ValueError):
                preserve_video_stabilization(invalid)

    def test_disable_snpe_spin(self):
        first, second = SNPE_SPIN_STORES
        store_x8 = bytes.fromhex('082001f9')
        store_xzr = bytes.fromhex('1f2001f9')
        original = (bytes(first) + store_x8 + bytes(second - first - 4) +
                    store_x8 + b'tail')
        expected = (bytes(first) + store_xzr + bytes(second - first - 4) +
                    store_xzr + b'tail')
        with patch('camera_compat.SNPE_SHA256', hashlib.sha256(original).hexdigest()), \
             patch('camera_compat.SNPE_FIXED_SHA256', hashlib.sha256(expected).hexdigest()):
            self.assertEqual(disable_snpe_spin(original), expected)
            for invalid in (original[:-1], expected, b''):
                with self.assertRaises(ValueError):
                    disable_snpe_spin(invalid)
            with patch('camera_compat.SNPE_FIXED_SHA256', 'unexpected'):
                with self.assertRaises(ValueError):
                    disable_snpe_spin(original)
        wrong_insn = bytes(first) + store_xzr + bytes(second - first - 4) + store_x8 + b'tail'
        with patch('camera_compat.SNPE_SHA256', hashlib.sha256(wrong_insn).hexdigest()):
            with self.assertRaises(ValueError):
                disable_snpe_spin(wrong_insn)
