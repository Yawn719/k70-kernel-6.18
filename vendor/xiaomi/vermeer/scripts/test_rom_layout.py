# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the ROM layout without a local ROM or a device."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from overlay import preserve_boot_control
from prepare_init_boot import first_stage_fstab


ROOT = Path(__file__).resolve().parents[4]
SYSTEM = b'system /system erofs ro wait,slotselect,avb=vbmeta_system,logical,first_stage_mount'


class RomLayoutTests(unittest.TestCase):
    def test_paired_images_enable_verification_without_system_rc(self):
        with tempfile.TemporaryDirectory() as tmp:
            def commands(*args):
                return subprocess.check_output(
                    ['make', '-s', '-n', '-f', 'build.mk', 'verify-boot',
                     'VERMEER_DEBUG_SU=0', 'ROM_DIR=' + tmp, *args], cwd=ROOT, text=True)

            expected = f'--stock-init "{tmp}/init_boot.img"'
            self.assertIn(expected, commands())
            (Path(tmp) / 'system-init.rc').touch()
            self.assertIn(expected, commands())
            self.assertNotIn('--stock-init', commands('VENDOR_BOOT_BASE=', 'INIT_BOOT_BASE='))

    def test_preserve_avb_order_and_slot(self):
        metadata = b'/dev/block/by-name/metadata /metadata f2fs noatime wait,formattable,first_stage_mount'
        vendor = b'vendor /vendor erofs ro wait,slotselect,avb=vbmeta,logical,first_stage_mount'
        stock = b'\n'.join([b'# stock', SYSTEM, metadata, vendor, b''])
        self.assertEqual(first_stage_fstab(stock), stock.replace(b',formattable', b''))

    def test_reject_incomplete_rom_policy(self):
        for avb in (b'', b'avb=', b'avb=vbmeta,avb=vbmeta_system'):
            with self.subTest(avb=avb), self.assertRaisesRegex(ValueError, 'AVB'):
                first_stage_fstab(SYSTEM.replace(b'avb=vbmeta_system', avb))
        with self.assertRaisesRegex(ValueError, 'logical /system'):
            first_stage_fstab(b'# no logical partitions')
        with self.assertRaisesRegex(ValueError, 'current slot'):
            first_stage_fstab(SYSTEM.replace(b'slotselect', b'slotselect_other'))

    def test_boot_control_without_vendor_image(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            rc = root / 'bt_qti.rc'
            rc.write_text('service vendor.bluetooth-btlinux /vendor/bin/hw/android.hardware.boot@1.2-service\n')
            (root / 'vermeer-btlinux-service').write_bytes(b'bluetooth')
            preserve_boot_control(root, None)
            self.assertNotIn('android.hardware.boot@', rc.read_text())
            self.assertIn('vendor.xiaomi.hardware.mimd@2.0-service', rc.read_text())
            self.assertEqual((root / 'vermeer-btlinux-mimd').read_bytes(), b'bluetooth')
