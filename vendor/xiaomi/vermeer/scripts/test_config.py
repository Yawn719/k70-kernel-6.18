# SPDX-License-Identifier: GPL-2.0-only
"""Host tests for the Vermeer GKI configuration overlay."""
import os
from pathlib import Path
import subprocess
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

    def test_lto_modes(self):
        root = Path(__file__).resolve().parents[4]
        # Exercise the real merge and mode switches without invoking Kbuild.
        env = {'PATH': os.environ['PATH'], 'HOME': str(self.output.parent)}
        command = ['make', '-f', 'build.mk', 'config', f'OUT_DIR={self.output.parent}',
                   '-o', 'prepare-config', 'kbuild=true', 'GKI_DDK_COMPAT=0']
        for args, thin in (([], True), (['LTO=thin'], True), (['LTO=none'], False)):
            with self.subTest(args=args):
                subprocess.run(command + args, cwd=root, env=env, check=True, capture_output=True)
                config = (self.output.parent / 'vermeer.requested').read_text().splitlines()
                self.assertEqual('CONFIG_LTO_CLANG_THIN=y' in config, thin)
                self.assertEqual('CONFIG_LTO_NONE=y' in config, not thin)
        result = subprocess.run(command + ['LTO=invalid'], cwd=root, env=env,
                                capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('LTO must be thin or none', result.stderr)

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
