# SPDX-License-Identifier: GPL-2.0-only
"""Host tests for the Vermeer GKI configuration overlay."""
from pathlib import Path
import tempfile
import unittest

from config import merge, verify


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

    def test_unexpected_debug(self):
        merge(self.output, self.base, [self.board])
        self.resolved.write_text(self.output.read_text() + 'CONFIG_XIAOMI_VERMEER_DEBUG=y\n')
        with self.assertRaisesRegex(ValueError, 'CONFIG_XIAOMI_VERMEER_DEBUG'):
            verify(self.resolved, self.output, [self.board])


if __name__ == '__main__':
    unittest.main()
