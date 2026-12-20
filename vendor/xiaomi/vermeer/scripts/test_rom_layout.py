# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the ROM layout without a local ROM or a device."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from overlay import migt_init, charger_monitor, configure_init, preserve_boot_control, restore_ric
from prepare_init_boot import first_stage_fstab


ROOT = Path(__file__).resolve().parents[4]
SYSTEM = b'system /system erofs ro wait,slotselect,avb=vbmeta_system,logical,first_stage_mount'


class RomLayoutTests(unittest.TestCase):
    def test_charger_monitor(self):
        rc = (b'on charger\n  start poweroffm64\nservice minidump64 /vendor/bin/minidump64\n'
              b'  class late_start\nservice poweroffm64 /vendor/bin/poweroffm64\n'
              b'    class late_start\n    oneshot\n    seclabel u:r:poweroffm64:s0\n')
        self.assertEqual(charger_monitor(rc), rc.replace(b'    oneshot', b'    disabled\n    oneshot'))
        with self.assertRaises(ValueError):
            charger_monitor(rc.replace(b'on charger', b'on boot'))

    def test_migt_init(self):
        setup = b'    chmod 0666 /dev/migt\n'
        sysfs = b'    restorecon /sys/module/migt/parameters/migt_freq\n'
        rc = setup + b'    restorecon /dev/migt\n' + sysfs
        self.assertEqual(migt_init(rc), setup + sysfs)
        for bad in (rc + rc, setup, sysfs):
            with self.assertRaises(ValueError):
                migt_init(bad)

    def test_ric_requires_both_stock_actions(self):
        rc = (b'service mi_ric_run_nonresident /vendor/bin/MI_RIC -r 1\n'
              b'service mi_ric_upload /vendor/bin/MI_RIC -u\n')
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            restore_ric(root, lambda path: rc)
            self.assertEqual((root / 'mi_ric.rc').read_bytes(), rc)
            for line in rc.splitlines():
                with self.assertRaises(ValueError):
                    restore_ric(root, lambda path: line)

    def test_millet_monitor_policy(self):
        base = 'on boot\n    setprop vendor.display.mixer_resolution 1440x3200\n'
        start = 'on property:sys.millet.monitor=1\n    start millet_monitor\n'
        stop = 'on property:sys.millet.monitor=2\n    stop millet_monitor\n'
        self.assertIn(start, configure_init(base + start))
        self.assertNotIn('stop millet_monitor', configure_init(base + start))
        self.assertIn(stop, configure_init(base + stop))
        self.assertNotIn('stop millet_monitor', configure_init(base + stop, bundled=True))
        self.assertIn(stop + start, configure_init(base + stop + start, bundled=True))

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
            self.assertNotIn('hardware.mimd@', rc.read_text())
            self.assertIn('/vendor/vm-system/vermeer-btlinux', rc.read_text())
            self.assertEqual((root / 'vermeer-btlinux').read_bytes(), b'bluetooth')
