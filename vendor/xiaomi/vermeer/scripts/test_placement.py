# SPDX-License-Identifier: GPL-2.0-only
import unittest

from overlay import perf_ready_action, place_composer, placement_action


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

    def test_perf_ready_after_normal_post_boot(self):
        trigger, command = perf_ready_action().splitlines()
        self.assertCountEqual(trigger.removeprefix('on ').split(' && '), [
            'property:init.svc.kernel-post-boot=stopped',
            'property:sys.boot_completed=1',
            'property:ro.product.device=vermeer',
            'property:ro.board.platform=kalama',
            'property:ro.build.version.incremental=OS4.0.2.0.XNKCNXM',
            'property:ro.vendor.build.version.incremental=OS4.0.2.0.XNKCNXM',
        ])
        # Don't overwrite an explicit 0 or fake the HAL's completion signal.
        self.assertEqual(command.split(), [
            'setprop', 'vendor.post_boot.parsed', '${vendor.post_boot.parsed:-1}',
        ])

    def test_only_composer_moves(self):
        header = 'service vendor.qti.hardware.display.composer /vendor/bin/hw/composer\n'
        group = '    writepid /dev/cpuset/system-background/tasks\n'
        tail = ('    writepid /sys/kernel/reserve_pool/pid\n\n'
                'service vendor.vermeer.allocator-hidl4 /vendor/bin/allocator\n' + group)
        self.assertEqual(place_composer(header + group + tail),
                         header + '    writepid /dev/cpuset/foreground/tasks\n' + tail)
        for invalid in (header + tail, header + group * 2 + tail, tail):
            with self.assertRaises(ValueError):
                place_composer(invalid)
