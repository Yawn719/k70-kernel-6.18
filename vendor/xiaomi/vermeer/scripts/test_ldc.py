# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the camera buffer ABI with padded, interleaved YUV planes."""
import ctypes
from pathlib import Path
import subprocess
import tempfile
import unittest

from camera_compat import LIBRARIES


class CameraTest(unittest.TestCase):
    def test_camera_planes(self):
        source = Path(__file__).resolve().parents[1] / 'hal/camera/ldc.c'
        with tempfile.TemporaryDirectory() as tmp:
            for name in LIBRARIES:
                with self.subTest(name=name):
                    path = Path(tmp) / name
                    capture = name == 'libalAILDC.so'
                    flags = ['-DCAPTURE'] if capture else []
                    subprocess.run(['cc', '-shared', '-fPIC', '-O2', *flags, source, '-o', path],
                                   check=True)
                    lib = ctypes.CDLL(str(path))
                    prefix = path.stem.removeprefix('lib') + '_Buffer_'
                    init = getattr(lib, prefix + ('Init_v2' if capture else 'Init'))
                    run = getattr(lib, prefix + 'Run')
                    deinit = getattr(lib, prefix + 'Deinit')
                    self.assertNotEqual(init(1, 162, 120, 162, 120, 160, 120, 176, 128, 0), 0)
                    self.assertEqual(init(1, 162, 120, 162, 120, 176, 128, 192, 128, int(capture)), 0)
                    y = (ctypes.c_uint8 * (176 * 120))()
                    uv = (ctypes.c_uint8 * (176 * 60))()
                    out_y = (ctypes.c_uint8 * (192 * 120))()
                    out_uv = (ctypes.c_uint8 * (192 * 60))()
                    for row in range(120):
                        y[row * 176:row * 176 + 162] = range(1, 163)
                    for row in range(60):
                        uv[row * 176:row * 176 + 162] = [34, 210] * 81
                    crop = (ctypes.c_uint16 * 4)(0, 0, 3280, 2464)
                    args = (1, y, uv, out_y, out_uv, 0, None, crop)
                    self.assertEqual(run(*args), 0)
                    self.assertGreater(out_y[0], 4)
                    self.assertLess(out_y[161], 159)
                    self.assertEqual(out_y[60 * 192 + 81], 82)
                    for row in range(60):
                        self.assertEqual(out_uv[row * 192:(row + 1) * 192], [34, 210] * 81 + [0] * 30)
                    self.assertEqual(deinit(1), 0)
                    self.assertNotEqual(run(*args), 0)

    def test_parallel_uniform_frame(self):
        """Exercise the three-stripe preview path used for larger frames."""
        source = Path(__file__).resolve().parents[1] / 'hal/camera/ldc.c'
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'libalLDC.so'
            subprocess.run(['cc', '-shared', '-fPIC', '-O2', source, '-o', path], check=True)
            lib = ctypes.CDLL(str(path))
            init = lib.alLDC_Buffer_Init
            run = lib.alLDC_Buffer_Run
            deinit = lib.alLDC_Buffer_Deinit
            width, height, stride, out_stride = 640, 480, 672, 704
            self.assertEqual(init(1, width, height, width, height, stride, height,
                                  out_stride, height, 0), 0)
            y = (ctypes.c_uint8 * (stride * height))(*([96] * (stride * height)))
            uv = (ctypes.c_uint8 * (stride * (height // 2)))(*([128] * (stride * (height // 2))))
            out_y = (ctypes.c_uint8 * (out_stride * height))()
            out_uv = (ctypes.c_uint8 * (out_stride * (height // 2)))()
            crop = (ctypes.c_uint16 * 4)(0, 0, 3280, 2464)
            self.assertEqual(run(1, y, uv, out_y, out_uv, 0, None, crop), 0)
            for row in range(height):
                self.assertEqual(bytes(out_y[row * out_stride:row * out_stride + width]), bytes([96]) * width)
            for row in range(height // 2):
                self.assertEqual(bytes(out_uv[row * out_stride:row * out_stride + width]), bytes([128]) * width)
            self.assertEqual(deinit(1), 0)
