# SPDX-License-Identifier: GPL-2.0-only
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import check_tree


@unittest.skipUnless(shutil.which('git'), 'Git required for baseline checks')
class BaselineTest(unittest.TestCase):
    def git(self, *args):
        return subprocess.check_output(['git', '-C', str(self.root), '-c', 'user.name=Test',
                                        '-c', 'user.email=test@example.org', *args],
                                       text=True).strip()

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.git('init', '-q')
        (self.root / 'Makefile').write_text('original')
        self.git('add', 'Makefile')
        self.tree = self.git('write-tree')
        self.base = self.git('commit-tree', self.tree, '-m', 'upstream')
        self.squash = self.git('commit-tree', self.tree, '-m', 'squash')
        self.git('update-ref', 'HEAD', self.squash)
        constants = patch.multiple(check_tree, BASE=self.base, SQUASH=self.squash,
                                   ACK_TREE=self.tree)
        constants.start()
        self.addCleanup(constants.stop)

    def test_published_history_without_upstream(self):
        with patch.object(check_tree, 'BASE', '0' * len(self.base)):
            check_tree.check_shared_paths(self.root)

    def test_upstream_history(self):
        self.git('update-ref', 'HEAD', self.base)
        check_tree.check_shared_paths(self.root)

    def test_unrelated_history_with_same_tree(self):
        other = self.git('commit-tree', self.tree, '-m', 'unrelated')
        self.git('update-ref', 'HEAD', other)
        with self.assertRaisesRegex(SystemExit, 'Missing ACK ancestor'):
            check_tree.check_shared_paths(self.root)

    def test_wrong_tree(self):
        with patch.object(check_tree, 'ACK_TREE', '0' * len(self.tree)):
            with self.assertRaisesRegex(SystemExit, 'tree mismatch'):
                check_tree.check_shared_paths(self.root)

    def test_changed_shared_path(self):
        (self.root / 'Makefile').write_text('changed')
        with self.assertRaisesRegex(SystemExit, 'Makefile'):
            check_tree.check_shared_paths(self.root)
