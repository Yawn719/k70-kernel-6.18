# SPDX-License-Identifier: GPL-2.0-only
import unittest

from overlay import placement_action


class PlacementTest(unittest.TestCase):
    def test_kalama_boot_defaults(self):
        trigger, *writes = placement_action().splitlines()
        self.assertEqual(trigger.split(' && '), [
            'on boot', 'property:ro.product.device=vermeer',
            'property:ro.board.platform=kalama',
            'property:ro.vendor.build.version.incremental=OS4.0.2.0.XNKCNXM',
        ])
        # Keep the ordinary foreground, top-app and display masks under Android control.
        self.assertCountEqual([line.split() for line in writes], [
            ['write', '/dev/cpuset/background/cpus', '0-2'],
            ['write', '/dev/cpuset/system-background/cpus', '0-3'],
            ['write', '/dev/cpuset/foreground/boost/cpus', '4-7'],
        ])
