# SPDX-License-Identifier: GPL-2.0-only
import unittest

from overlay import boot_dexopt_actions


class BootDexoptTest(unittest.TestCase):
    def simulate(self, **overrides):
        props = {
            'ro.product.device': 'vermeer', 'ro.board.platform': 'kalama',
            'ro.build.version.incremental': 'OS4.0.2.0.XNKCNXM',
            'ro.vendor.build.version.incremental': 'OS4.0.2.0.XNKCNXM',
            'pm.dexopt.first-boot': 'verify', 'pm.dexopt.boot-after-ota': 'verify',
            'pm.dexopt.boot-after-ota.concurrency': '4', **overrides,
        }
        changes = {}
        for block in boot_dexopt_actions().strip().split('\n\n'):
            header, *commands = block.splitlines()
            event, *conditions = header.split(' && property:')
            self.assertEqual(event, 'on init')
            if any(props.get(k) != v for k, v in (c.split('=') for c in conditions)):
                continue
            for cmd in commands:
                verb, key, value = cmd.split()
                self.assertEqual(verb, 'setprop')
                if '$' in value:
                    self.assertEqual(value, '${' + key + ':-2}')
                    value = props.get(key) or '2'
                changes[key] = value
        return changes

    def test_native_boot_reasons_only(self):
        self.assertEqual(self.simulate(), {
            'pm.dexopt.first-boot': 'speed-profile',
            'pm.dexopt.first-boot.concurrency': '2',
            'pm.dexopt.boot-after-ota.concurrency': '2',
        })

    def test_other_builds_and_overrides(self):
        for key in ('ro.product.device', 'ro.board.platform', 'ro.build.version.incremental',
                    'ro.vendor.build.version.incremental'):
            self.assertEqual(self.simulate(**{key: 'other'}), {})
        self.assertEqual(self.simulate(**{'pm.dexopt.first-boot': 'skip',
                                         'pm.dexopt.boot-after-ota': 'speed-profile'}), {})
        self.assertEqual(self.simulate(**{'pm.dexopt.first-boot.concurrency': '1',
                                         'pm.dexopt.boot-after-ota.concurrency': '1'}), {
            'pm.dexopt.first-boot': 'speed-profile', 'pm.dexopt.first-boot.concurrency': '1',
        })
