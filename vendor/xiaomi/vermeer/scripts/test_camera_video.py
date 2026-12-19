# SPDX-License-Identifier: GPL-2.0-only
import hashlib
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from camera_compat import preserve_video_stabilization


class VideoTest(unittest.TestCase):
    def test_linear_camera_buffers(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'qc2'
            subprocess.run(['c++', '-std=c++17', '-O2', '-pthread', '-fno-builtin',
                            Path(__file__).with_name('test_qc2.cpp'), '-ldl', '-o', exe], check=True)
            subprocess.run([exe], check=True)

    def test_opencl_mfsr_adapter(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'opencl_mfsr_test'
            subprocess.run(['cc', '-std=c11', '-O2', '-Wall', '-Werror',
                            Path(__file__).with_name('test_opencl_mfsr.c'), '-o', exe], check=True)
            subprocess.run([exe], check=True)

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
