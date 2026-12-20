# SPDX-License-Identifier: GPL-2.0-only
import hashlib
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from overlay import configure_camera_preview
from camera_compat import (OS402, QNN_LIB, SNPE_SPIN_STORES, STREAM_CONFIG, disable_snpe_spin,
                           fix_hdr_cleanup, preserve_video_stabilization, qnn_input, stream_input,
                           use_sat_yuv_hdr)


class VideoTest(unittest.TestCase):
    def test_camera_preview(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "camxoverridesettings.txt"
            base = ("#Enable earlyPCR\nnumPCRsBeforeStreamOn=1\n"
                    "enablePreviewFusion=TRUE\nmultiCameraEnable=TRUE\n")
            path.write_text(base)
            configure_camera_preview(path, OS402 + "\n")
            self.assertEqual(path.read_text(), base.replace("Fusion=TRUE", "Fusion=FALSE"))
            path.write_text(base)
            configure_camera_preview(path, OS402 + ".other\n")
            self.assertEqual(path.read_text(), base.replace("=1", "=3"))
            for invalid in ("", base * 2, base.replace("=1", "=3"),
                            base.replace("enablePreviewFusion=TRUE\n", ""),
                            base + "enablePreviewFusion=FALSE\n"):
                path.write_text(invalid)
                with self.assertRaises(ValueError):
                    configure_camera_preview(path, OS402)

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
        prefix = bytes(offset - 4) + bytes.fromhex('41020054')
        suffix = bytes(0x55b4 - offset - 4) + bytes.fromhex('bffe9f08')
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

    def test_preserve_stabilization(self):
        prefix = bytes(0x19deb8)
        original = prefix + bytes.fromhex('1f010039') + b'tail'
        expected = prefix + bytes.fromhex('1f2003d5') + b'tail'
        with patch('camera_compat.CAMERA_SHA256', hashlib.sha256(original).hexdigest()), \
             patch('camera_compat.EIS_SHA256', hashlib.sha256(expected).hexdigest()):
            self.assertEqual(preserve_video_stabilization(original), expected)
            for invalid in (original[:-1], expected, b''):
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
