# SPDX-License-Identifier: GPL-2.0-only
import subprocess
import tempfile
import unittest
import zipfile
from unittest.mock import patch
from pathlib import Path

from anykernel import package


class AnyKernelTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        (self.root / 'include/config').mkdir(parents=True)
        (self.root / 'include/config/kernel.release').write_text('6.18.test')
        self.parts = ('boot', 'vendor_boot', 'init_boot')
        files = {'Image': self.root / 'Image'}
        files['Image'].write_bytes(b'new')
        for part in self.parts:
            files[part + '.size'] = self.root / (part + '.size')
            files[part + '.size'].write_text('3')
        with patch('anykernel.payloads', return_value=files):
            package(self.root, 'release', False)
        self.work = self.root / 'work'
        with zipfile.ZipFile(self.root / 'AnyKernel3-vermeer-release.zip') as archive:
            self.assertIsNone(archive.testzip())
            self.assertFalse(any(name.endswith('.img') for name in archive.namelist()))
            archive.extractall(self.work)
        for slot in ('_a', '_b'):
            for part in self.parts:
                name = part + slot
                (self.work / name).write_bytes(b'old')
                sysfs = self.work / 'sys' / name
                sysfs.mkdir(parents=True)
                (sysfs / 'uevent').write_text('PARTNAME=' + name + '\n')

    def install(self, slot, fail=False, dry=False):
        # Run the archived installer with file-backed partitions and synthetic sysfs.
        script = (self.work / 'anykernel.sh').read_text()
        script = script.replace('[ -b "$node" ]', '[ -f "$node" ]').replace('/sys/class/block/', 'sys/')
        core = (self.work / 'tools/ak3-core.sh').read_text().replace('/dev/block/by-name/', './')
        (self.work / 'tools/ak3-core.sh').write_text(core.replace('/dev/block/', './mock-block/'))
        mock = '''
getprop() { if [ "$1" = ro.boot.slot_suffix ]; then echo "$_slot"; fi; }
blockdev() { stat -c %s "$2"; }
sync() { :; }
ash() {
    for part in boot init_boot vendor_boot; do cp Image "$part.img"; done
}
dd() {
    command dd "$@" || return 1
    if [ "$1" = if=init_boot.img ] && [ "$_fail" = True ]; then return 1; fi
}
'''
        result = subprocess.run(['bash', '-c', mock + script], cwd=self.work, capture_output=True,
                                env={'_slot': slot, '_fail': str(fail), 'VERMEER_DRY_RUN': str(int(dry)), 'OUTFD': '1'})
        return result.returncode

    def check_slot(self, slot, changed=False):
        for part in self.parts:
            expected = (self.work / f'{part}.img').read_bytes() if changed else b'old'
            self.assertEqual((self.work / (part + slot)).read_bytes(), expected)

    def test_active_only(self):
        self.assertEqual(self.install('_b'), 0)
        self.check_slot('_b', True)
        self.check_slot('_a')

    def test_dry_run(self):
        self.assertEqual(self.install('_b', dry=True), 0)
        self.assertTrue((self.work / 'boot.img').is_file())
        self.check_slot('_b')

    def test_physical_boot_size(self):
        # Exercise the actual 96/192 MiB size exception with scaled test files.
        installer = self.work / 'anykernel.sh'
        installer.write_text(installer.read_text().replace('100663296:201326592', '3:6'))
        (self.work / 'boot_b').write_bytes(b'oldold')
        result = self.install('_b')
        self.assertTrue((self.work / 'backup/boot').exists())
        self.assertNotEqual(result, 0)  # Mock patcher still produced only three bytes.
        self.assertEqual((self.work / 'boot_b').read_bytes(), b'oldold')

    def test_unknown_slot(self):
        self.assertNotEqual(self.install('_c'), 0)
        self.check_slot('_a')
        self.check_slot('_b')

    def test_wrong_partition(self):
        (self.work / 'sys/boot_a/uevent').write_text('PARTNAME=boot_b\n')
        self.assertNotEqual(self.install('_a'), 0)
        self.check_slot('_a')

    def test_mismatched_size(self):
        (self.work / 'boot_a').write_bytes(b'larger')
        self.assertNotEqual(self.install('_a'), 0)
        self.assertEqual((self.work / 'vendor_boot_a').read_bytes(), b'old')

    def test_checksum(self):
        (self.work / 'Image').write_bytes(b'bad')
        self.assertNotEqual(self.install('_a'), 0)
        self.check_slot('_a')

    def test_restore(self):
        self.assertNotEqual(self.install('_a', fail=True), 0)
        self.assertTrue((self.work / 'backup/init_boot').exists())
        self.check_slot('_a')
        self.check_slot('_b')
