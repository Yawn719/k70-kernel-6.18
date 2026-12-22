# SPDX-License-Identifier: GPL-2.0-only
"""Check SELinux labels as stored in the final Vermeer EROFS."""
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

XATTR = 'security.selinux'


def labels(root):
    result = {}
    for path in (root, *sorted(root.rglob('*'))):
        name = path.relative_to(root)
        # mkfs.erofs enumerates xattrs. Some tmpfs mounts allow getxattr
        # by name while silently omitting security.selinux from listxattr.
        if XATTR not in os.listxattr(path, follow_symlinks=False):
            raise ValueError(f'{root}: {name} lacks enumerable {XATTR}. '
                             'Use an xattr-capable output filesystem such as ext4')
        value = os.getxattr(path, XATTR, follow_symlinks=False).rstrip(b'\0')
        if not value:
            raise ValueError(f'{name}: empty {XATTR}')
        result[name] = value
    return result


def verify_labels(image, expected=None):
    with TemporaryDirectory(dir=image.parent, prefix='.label-check-') as tmp:
        root = Path(tmp) / 'readback'
        subprocess.run(['fsck.erofs', '--xattrs', f'--extract={root}', image], check=True)
        actual = labels(root)
        if expected is not None and actual != expected:
            changed = sorted(k for k in actual.keys() | expected.keys()
                             if actual.get(k) != expected.get(k))
            raise ValueError(f'{image}: SELinux label changed at {changed[0]}')
        print(f'Checked {len(actual)} SELinux labels in {image.name}')
