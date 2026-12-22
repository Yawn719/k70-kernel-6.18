# SPDX-License-Identifier: GPL-2.0-only
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest import TestCase, mock

from overlay_labels import labels, verify_labels, XATTR


class OverlayLabels(TestCase):
    def test_listxattr_omission(self):
        with TemporaryDirectory() as tmp, mock.patch('os.listxattr', return_value=[]), \
                mock.patch('os.getxattr', return_value=b'u:object_r:vendor_file:s0'):
            with self.assertRaisesRegex(ValueError, 'enumerable security.selinux'):
                labels(Path(tmp))

    def test_readback(self):
        with TemporaryDirectory() as tmp, mock.patch('overlay_labels.subprocess.run'), \
                mock.patch('os.listxattr', return_value=[XATTR]), \
                mock.patch('os.getxattr', return_value=b'u:object_r:vendor_file:s0\0'):
            image = Path(tmp) / 'overlay.erofs'
            verify_labels(image, {Path('.'): b'u:object_r:vendor_file:s0'})
            for expected in ({}, {Path('.'): b'other'}, {Path('missing'): b'x'}):
                with self.assertRaisesRegex(ValueError, 'label changed'):
                    verify_labels(image, expected)
