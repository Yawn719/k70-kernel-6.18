# SPDX-License-Identifier: GPL-2.0-only
"""Host tests for the Vermeer GKI configuration overlay."""
from pathlib import Path
import tempfile
import unittest

from config import merge, verify, verify_overlay_capacity


class ConfigTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.base, self.board, self.output, self.resolved = (
            Path(tmp.name, name) for name in ('gki', 'board', 'merged', 'resolved'))
        self.base.write_text('CONFIG_SAMPLE=m\nCONFIG_KEEP=y\nCONFIG_DROP=y\n')
        self.board.write_text('CONFIG_SAMPLE=y\n# CONFIG_DROP is not set\n')

    def test_merge(self):
        merge(self.output, self.base, [self.board])
        self.assertEqual(self.output.read_text(), 'CONFIG_SAMPLE=y\nCONFIG_KEEP=y\n'
                         '# CONFIG_DROP is not set\n')
        verify(self.output, self.output, [self.board])

    def test_duplicate(self):
        with self.assertRaisesRegex(ValueError, 'already in'):
            merge(self.output, self.base, [self.board, self.board])

    def test_unmet_dependency(self):
        merge(self.output, self.base, [self.board])
        self.resolved.write_text('CONFIG_KEEP=y\n')
        with self.assertRaisesRegex(ValueError, 'CONFIG_SAMPLE'):
            verify(self.resolved, self.output, [self.board])

    def test_ram15(self):
        config = {'CONFIG_BLK_DEV_RAM': 'y', 'CONFIG_BLK_DEV_RAM_SIZE': '32768',
                  'CONFIG_BLK_DEV_RAM_COUNT': '16'}
        verify_overlay_capacity(config, 32 << 20)
        for size in (0, 4095, (32 << 20) + 4096):
            with self.assertRaisesRegex(ValueError, 'overlay size'):
                verify_overlay_capacity(config, size)
        config['CONFIG_BLK_DEV_RAM_SIZE'] = '8192'
        with self.assertRaisesRegex(ValueError, 'overlay size'):
            verify_overlay_capacity(config, 28 << 20)
        config['CONFIG_BLK_DEV_RAM_COUNT'] = '15'
        with self.assertRaisesRegex(ValueError, 'built-in ram15'):
            verify_overlay_capacity(config, 4096)

    def test_unexpected_debug(self):
        merge(self.output, self.base, [self.board])
        self.resolved.write_text(self.output.read_text() + 'CONFIG_XIAOMI_VERMEER_DEBUG=y\n')
        with self.assertRaisesRegex(ValueError, 'CONFIG_XIAOMI_VERMEER_DEBUG'):
            verify(self.resolved, self.output, [self.board])


if __name__ == '__main__':
    unittest.main()
