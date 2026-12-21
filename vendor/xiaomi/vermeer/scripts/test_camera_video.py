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
from camera_compat import (OS402, QNN_LIB, SNPE_SPIN_STORES, STREAM_CONFIG, disable_snpe_spin,
                           fix_hdr_cleanup, preserve_video_stabilization, qnn_input, stream_input,
                           allow_camera_p010, use_sat_yuv_hdr)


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
                    "enablePreviewFusion=TRUE\nmultiCameraEnable=TRUE\n") + front
            path.write_text(base)
            configure_camera_preview(path, OS402 + "\n")
            self.assertEqual(path.read_text(), base.replace("Fusion=TRUE", "Fusion=FALSE").replace(front, ""))
            path.write_text(base)
            configure_camera_preview(path, OS402 + ".other\n")
            self.assertEqual(path.read_text(), base.replace("=1", "=3"))
            for invalid in ("", base * 2, base + front, base.replace(front, ""), base.replace("=1", "=3"),
                            base.replace("enablePreviewFusion=TRUE\n", ""),
                            base + "enablePreviewFusion=FALSE\n"):
                path.write_text(invalid)
                with self.assertRaises(ValueError):
                    configure_camera_preview(path, OS402)

    def test_camera_p010(self):
        base = self.read_asset('allocator-service')
        data = allow_camera_p010(base)
        with self.assertRaises(ValueError):
            allow_camera_p010(data)
        with self.assertRaises(ValueError):
            allow_camera_p010(base[:-1])

        # Decode the new AArch64 branches against the actual allocation and
        # capability entry points. Offsets here are relative to the file.
        def word(pc):
            return struct.unpack_from('<I', data, pc)[0]

        def target(pc, bits, shift):
            delta = (word(pc) >> shift) & ((1 << bits) - 1)
            if delta & (1 << (bits - 1)):
                delta -= 1 << bits
            return pc + 4 * delta

        self.assertEqual(word(0x18684) & 0xfff8001f, 0x3770001b)
        self.assertEqual(target(0x18684, 14, 5), 0x18728)
        for entry, reg, reject, accept in ((0x18698, 27, 0x186a4, 0x18728),
                                           (0x1906c, 5, 0x19078, 0x19080)):
            self.assertEqual(word(entry - 4), 0x7100d87f)  # cmp w3, #0x36
            self.assertEqual(word(entry) & 0xff00001f, 0x54000000)
            self.assertEqual(word(entry + 4), 0x7100447f)  # cmp w3, #0x11
            for usage in (0x10000040430322, 0x30300, 0x10300, 0x20300, 0x300):
                pc = target(entry, 19, 5)
                for _ in range(2):
                    insn = word(pc)
                    self.assertEqual(insn & 0xff00001f, 0x36000000 | reg)
                    if not usage & (1 << ((insn >> 19) & 31)):
                        pc = target(pc, 14, 5)
                        break
                    pc += 4
                else:
                    self.assertEqual(word(pc) >> 26, 5)
                    pc = target(pc, 26, 0)
                self.assertEqual(pc, accept if usage & 0x30000 == 0x30000 else reject)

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
