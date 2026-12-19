# SPDX-License-Identifier: GPL-2.0-only
import unittest

from overlay import graphics_tail


class GraphicsTest(unittest.TestCase):
    def test_board_tail(self):
        keep = '\nro.vendor.display.default_fps=120\npersist.vendor.camera.ts.beauty.enabled=0\n'
        tail = ('\ndebug.sf.disable_backpressure=1\n# Bypass libalAILDC.so (old stack)\n'
                'persist.vendor.camera.LDC.debug=192\n' + keep[1:])
        self.assertEqual(graphics_tail(tail), keep)
        self.assertEqual(graphics_tail(keep), keep)
