# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the ROM layout without a local ROM or a device."""
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest import mock

import overlay
from overlay import (ANNO_WRITEBACK_BLOCK, DIAGCOMMD_DISABLED_RC, DIAGCOMMD_RC_SHA256,
                     FASTRPC_CDSP_FILE_CONTEXTS, FASTRPC_CDSP_UEVENTD,
                     MAINLINE_SYSFS_GENFSCON, MI_DISPLAY_SYSFS_GENFSCON,
                     OS402_SEPOLICY_ALLOW,
                     CAMERA_PROVIDER_ANCHOR, CAMERA_PROVIDER_HEAP_LINE,
                     MIUI_POST_BOOT_BLOCK, PERFSERVICE_SWAP_BLOCK,
                     USERDATA_COMPRESS_EXTS, USERDATA_COMPRESS_OPTIONS,
                     append_device_rules, apply_mainline_sysfs_genfscon,
                     apply_mi_display_genfscon, apply_os402_sepolicy_allow,
                     charger_monitor, configure_init,
                     disable_diagcommd, fix_camera_provider_rc, fix_citsensor_impl,
                     fix_miui_ext_rc,
                     fix_perfservice_rc, migt_init,
                     preserve_boot_control, restore_ric, strip_anno_writeback, userdata_policy)
from prepare_init_boot import first_stage_fstab


ROOT = Path(__file__).resolve().parents[4]
SYSTEM = b'system /system erofs ro wait,slotselect,avb=vbmeta_system,logical,first_stage_mount'
DATA = ('/dev/block/by-name/userdata /data f2fs rw,nosuid,nodev,nodiscard,inlinecrypt '
        'latemount,wait,fileencryption=xts,keydirectory=/metadata/vold,metadata_encryption=xts')
F2FS = (DATA.replace('rw,nosuid,nodev,nodiscard,inlinecrypt',
                     'discard,reserve_root=32768,resgid=1065,fsync_mode=nobarrier,inlinecrypt,gc_merge,atgc')
        + ',check,quota,checkpoint=fs,formattable')
MIFS = F2FS.replace(' f2fs ', ' mifs ').replace(',atgc', '')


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
        mount = b'    mount_all /vendor/etc/charger_fw_fstab.qti --early\n'
        rc = (setup + b'    restorecon /dev/migt\n' + sysfs +
              b'    wait_for_prop vendor.all.modules.ready 1\n' + mount)
        self.assertEqual(migt_init(rc), setup + sysfs + mount +
                         b'    exec_start vendor.modprobe\n')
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
                     'VERMEER_DEBUG_SU=0', 'ROM_DIR=' + tmp, *args], cwd=ROOT, text=True,
                    env={'PATH': os.environ['PATH']})

            expected = f'--stock-init "{tmp}/init_boot.img"'
            self.assertIn(expected, commands())
            (Path(tmp) / 'system-init.rc').touch()
            self.assertIn(expected, commands())
            self.assertNotIn('--stock-init', commands('VENDOR_BOOT_BASE=', 'INIT_BOOT_BASE='))
            (Path(tmp) / 'vendor.img').touch()
            self.assertNotIn('--userdata-fscompress', commands())
            enabled = commands('USERDATA_FSCOMPRESS=1')
            self.assertIn('--userdata-fscompress', enabled)
            self.assertNotIn('--allow-userdata-format', enabled)

    def test_preserve_avb_order_and_slot(self):
        metadata = b'/dev/block/by-name/metadata /metadata f2fs noatime wait,formattable,first_stage_mount'
        vendor = b'vendor /vendor erofs ro wait,slotselect,avb=vbmeta,logical,first_stage_mount'
        stock = b'\n'.join([b'# stock', SYSTEM, metadata, metadata.replace(b'f2fs', b'mifs'),
                            F2FS.encode(), MIFS.encode(), vendor, b''])
        self.assertEqual(first_stage_fstab(stock), stock.replace(b',formattable', b''))

    def test_userdata_fallback(self):
        expected = (DATA.replace('nodiscard,inlinecrypt',
                                 'inlinecrypt,discard,gc_merge,atgc,reserve_root=32768,resgid=1065,fsync_mode=nobarrier')
                    + ',check,quota,checkpoint=fs')
        stock = F2FS + '\n' + MIFS
        self.assertEqual(userdata_policy(DATA, F2FS + '\n# ' + MIFS, False), expected + '\n')
        for allow in (False, True):
            first = expected + (',formattable' if allow else '')
            self.assertEqual(userdata_policy(DATA + '\n# end', stock, allow),
                             first + '\n# end\n')

    def test_userdata_fscompress_is_a_formatter_request(self):
        stock = F2FS + '\n' + MIFS
        self.assertLessEqual(len(USERDATA_COMPRESS_EXTS), 16)
        self.assertTrue(all(ext and len(ext) < 8 and ext != '*' for ext in USERDATA_COMPRESS_EXTS))
        for allow in (False, True):
            normal = userdata_policy(DATA, stock, allow).splitlines()
            requested = userdata_policy(DATA, stock, allow, fscompress=True).splitlines()
            self.assertEqual(len(requested), 1)
            self.assertEqual([line.split()[2] for line in requested], ['f2fs'])
            base_cols = normal[0].split()
            req_cols = requested[0].split()
            self.assertEqual(req_cols[:3], base_cols[:3])
            self.assertEqual(req_cols[3].split(','),
                             base_cols[3].split(',') + list(USERDATA_COMPRESS_OPTIONS))
            self.assertEqual(req_cols[4], base_cols[4] + ',fscompress')
            opts, flags = (column.split(',') for column in req_cols[3:])
            self.assertNotIn('fscompress', opts)
            self.assertEqual(flags.count('fscompress'), 1)
            self.assertEqual('formattable' in flags, allow)
        normal = userdata_policy(DATA, stock, False)
        self.assertNotIn('fscompress', normal)
        self.assertNotIn('compress_extension=', normal)

    def test_userdata_fscompress_keeps_policy_checks(self):
        for flag in ('fscompress', 'fscompress=1'):
            with self.assertRaisesRegex(ValueError, 'fscompress'):
                userdata_policy(DATA + ',' + flag, F2FS, False, fscompress=True)
        with self.assertRaisesRegex(ValueError, 'compression option'):
            userdata_policy(DATA.replace('inlinecrypt', 'inlinecrypt,compress_mode=user'),
                            F2FS, False, fscompress=True)
        bad = MIFS.replace('metadata_encryption=xts', 'metadata_encryption=other')
        with self.assertRaisesRegex(ValueError, 'metadata_encryption'):
            userdata_policy(DATA, F2FS + '\n' + bad, False, fscompress=True)

    def test_userdata_gc_policy_is_per_rom_entry(self):
        first = F2FS.replace('discard,', 'discard_unit=block,').replace(',gc_merge,atgc', '')
        second = MIFS.replace('discard,', 'nodiscard,').replace('gc_merge', 'nogc_merge')
        result = userdata_policy(DATA, first + '\n' + second, False)
        self.assertEqual([line.split()[3] for line in result.splitlines()],
                         ['rw,nosuid,nodev,nodiscard,inlinecrypt,reserve_root=32768,resgid=1065,fsync_mode=nobarrier'])
        bad = MIFS.replace('gc_merge', 'gc_merge,nogc_merge')
        with self.assertRaisesRegex(ValueError, 'Invalid ROM userdata gc_merge'):
            userdata_policy(DATA, first + '\n' + bad, False)

    def test_reject_ambiguous_userdata_mount_options(self):
        for opt in ('nodiscard', 'discard', 'nogc_merge', 'gc_merge', 'atgc', 'discard=on'):
            bad = F2FS.replace('inlinecrypt', 'inlinecrypt,' + opt)
            with self.subTest(opt=opt), self.assertRaisesRegex(ValueError, 'Invalid ROM userdata'):
                userdata_policy(DATA, bad, False)
        for bad in (
            F2FS.replace('reserve_root=32768', 'reserve_root=0'),
            F2FS.replace('reserve_root=32768', 'reserve_root=abc'),
            F2FS.replace('reserve_root=32768', 'reserve_root'),
            F2FS.replace('reserve_root=32768', 'reserve_root=32768,reserve_root=1024'),
            F2FS.replace('resgid=1065', 'resgid=bad'),
            F2FS.replace('resgid=1065', 'resgid=1065,resgid=1000'),
            F2FS.replace('fsync_mode=nobarrier', 'fsync_mode=unknown'),
            F2FS.replace('fsync_mode=nobarrier', 'fsync_mode=posix,fsync_mode=nobarrier'),
            F2FS.replace('reserve_root=32768,', ''),
        ):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                userdata_policy(DATA, bad, False)
        with self.assertRaisesRegex(ValueError, 'Invalid ROM userdata gc_merge'):
            userdata_policy(DATA, F2FS + '\n' + MIFS.replace('gc_merge', 'gc_merge,nogc_merge'), False)

    def test_reject_incompatible_mifs(self):
        for bad in (MIFS + '\n' + MIFS, MIFS.replace('/by-name/', '/wrong/by-name/'),
                    MIFS.replace('inlinecrypt', 'noatime'), MIFS.replace('xts', 'other'),
                    MIFS.replace('/metadata/vold', '/other'), MIFS.replace('quota,', ''),
                    MIFS.replace('checkpoint=fs', 'checkpoint=fs,checkpoint=block')):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                userdata_policy(DATA, F2FS + '\n' + bad, False)
        with self.assertRaises(ValueError):
            userdata_policy(DATA, F2FS + '\n' + MIFS.replace(',formattable', ''), True)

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

    def test_mainline_sysfs_genfscon(self):
        self.assertEqual(len(MAINLINE_SYSFS_GENFSCON), 21)
        for rule in MAINLINE_SYSFS_GENFSCON:
            self.assertTrue(rule.startswith('(genfscon sysfs "/devices/platform/'))
            self.assertNotIn('*', rule)
            self.assertTrue(rule.endswith('((s0) (s0))))'))
        policy = apply_mainline_sysfs_genfscon('; existing\n')
        self.assertEqual(apply_mainline_sysfs_genfscon(policy), policy)
        for rule in MAINLINE_SYSFS_GENFSCON:
            self.assertEqual(policy.splitlines().count(rule), 1)
        ucsi = ('(genfscon sysfs "/devices/platform/pmic-glink/pmic_glink.ucsi.0/power_supply/'
                'ucsi-source-psy-pmic_glink.ucsi.01" (u object_r vendor_sysfs_usb_supply ((s0) (s0))))')
        self.assertIn(ucsi, MAINLINE_SYSFS_GENFSCON)
        ufs_block = ('(genfscon sysfs "/devices/platform/soc/1d84000.ufshc/host0/target0:0:0/'
                     '0:0:0:0/block" (u object_r sysfs_devices_block ((s0) (s0))))')
        self.assertIn(ufs_block, MAINLINE_SYSFS_GENFSCON)
        self.assertEqual(sum('sysfs_wakeup' in rule for rule in MAINLINE_SYSFS_GENFSCON), 19)

    def test_strip_anno_writeback(self):
        before = 'on early-init\n    rmdir /dev/bootchart\n\n'
        after = 'on init\n    sysclktz 0\n'
        self.assertEqual(strip_anno_writeback(before + ANNO_WRITEBACK_BLOCK + '\n' + after),
                         before + after)
        self.assertEqual(strip_anno_writeback(before + ANNO_WRITEBACK_BLOCK + after),
                         before + after)
        with self.assertRaisesRegex(ValueError, 'Missing'):
            strip_anno_writeback(before + after)
        with self.assertRaisesRegex(ValueError, 'extra'):
            strip_anno_writeback(ANNO_WRITEBACK_BLOCK + '    write /dev/memcg/x/memory.anno_writeback_foo 1\n')

    def test_disable_diagcommd(self):
        sample = b'synthetic diagcommd rc'
        digest = hashlib.sha256(sample).hexdigest()
        with mock.patch.object(overlay, 'DIAGCOMMD_RC_SHA256', digest):
            self.assertEqual(disable_diagcommd(sample, '', ''), DIAGCOMMD_DISABLED_RC)
            with self.assertRaisesRegex(ValueError, 'diagcommd transition'):
                disable_diagcommd(sample, '/vendor/bin/diagcommd u:object_r:vendor_diag_exec:s0', '')
            with self.assertRaisesRegex(ValueError, 'diagcommd transition'):
                disable_diagcommd(sample, '', '(typetransition init_33_0 vendor_diag_exec process vendor_diag)')
            with self.assertRaisesRegex(ValueError, 'Unexpected OS4 diagcommd.rc'):
                disable_diagcommd(sample + b'\n', '', '')
        self.assertEqual(len(DIAGCOMMD_RC_SHA256), 64)

    def test_fix_system_ext_rc(self):
        miui = b'on post-fs\n    foo\n\n' + MIUI_POST_BOOT_BLOCK + b'# tail\n'
        miui_sha = hashlib.sha256(miui).hexdigest()
        with (mock.patch.object(overlay, 'MIUI_EXT_RC_SHA256', miui_sha),
              mock.patch.object(overlay, 'MIUI_EXT_RC_SIZE', len(miui))):
            self.assertEqual(fix_miui_ext_rc(miui), b'on post-fs\n    foo\n\n# tail\n')
        with self.assertRaisesRegex(ValueError, 'init.miui.ext.rc'):
            fix_miui_ext_rc(miui)
        dup_miui = miui + b'start miui-post-boot\n'
        with (mock.patch.object(overlay, 'MIUI_EXT_RC_SHA256', hashlib.sha256(dup_miui).hexdigest()),
              mock.patch.object(overlay, 'MIUI_EXT_RC_SIZE', len(dup_miui))):
            with self.assertRaisesRegex(ValueError, 'extra miui-post-boot'):
                fix_miui_ext_rc(dup_miui)

        perf = b'service vendor.perfservice /system_ext/bin/perfservice\n\n' + PERFSERVICE_SWAP_BLOCK + b'# tail\n'
        perf_sha = hashlib.sha256(perf).hexdigest()
        with (mock.patch.object(overlay, 'PERFSERVICE_RC_SHA256', perf_sha),
              mock.patch.object(overlay, 'PERFSERVICE_RC_SIZE', len(perf))):
            self.assertEqual(fix_perfservice_rc(perf),
                             b'service vendor.perfservice /system_ext/bin/perfservice\n\n# tail\n')
        with self.assertRaisesRegex(ValueError, 'perfservice.rc'):
            fix_perfservice_rc(perf)
        dup_perf = perf + b'swapon_all /vendor/etc/fstab.default\n'
        with (mock.patch.object(overlay, 'PERFSERVICE_RC_SHA256', hashlib.sha256(dup_perf).hexdigest()),
              mock.patch.object(overlay, 'PERFSERVICE_RC_SIZE', len(dup_perf))):
            with self.assertRaisesRegex(ValueError, 'extra perfservice'):
                fix_perfservice_rc(dup_perf)

        cam_rc = b'service vendor.camera-provider /odm/bin/hw/svc\n' + CAMERA_PROVIDER_ANCHOR + b'    class hal\n'
        with (mock.patch.object(overlay, 'CAMERA_PROVIDER_RC_SHA256', hashlib.sha256(cam_rc).hexdigest()),
              mock.patch.object(overlay, 'CAMERA_PROVIDER_RC_SIZE', len(cam_rc))):
            self.assertEqual(
                fix_camera_provider_rc(cam_rc),
                b'service vendor.camera-provider /odm/bin/hw/svc\n'
                + CAMERA_PROVIDER_ANCHOR + CAMERA_PROVIDER_HEAP_LINE + b'    class hal\n')
        with self.assertRaisesRegex(ValueError, 'camera.provider-service_64.rc'):
            fix_camera_provider_rc(cam_rc)
        dup_cam = cam_rc + CAMERA_PROVIDER_HEAP_LINE
        with (mock.patch.object(overlay, 'CAMERA_PROVIDER_RC_SHA256', hashlib.sha256(dup_cam).hexdigest()),
              mock.patch.object(overlay, 'CAMERA_PROVIDER_RC_SIZE', len(dup_cam))):
            with self.assertRaisesRegex(ValueError, 'existing ADSP_LISTENER_HEAP_ID'):
                fix_camera_provider_rc(dup_cam)
        bad_anchor = cam_rc + CAMERA_PROVIDER_ANCHOR
        with (mock.patch.object(overlay, 'CAMERA_PROVIDER_RC_SHA256', hashlib.sha256(bad_anchor).hexdigest()),
              mock.patch.object(overlay, 'CAMERA_PROVIDER_RC_SIZE', len(bad_anchor))):
            with self.assertRaisesRegex(ValueError, 'user line'):
                fix_camera_provider_rc(bad_anchor)

        cit = bytearray(b'\x00' * 0x20)
        cit[0:4] = (0x34000768).to_bytes(4, 'little')
        expected_cit = bytearray(cit)
        expected_cit[0:4] = (0x1400003b).to_bytes(4, 'little')
        with (mock.patch.object(overlay, 'CITSENSOR_IMPL_SIZE', len(cit)),
              mock.patch.object(overlay, 'CITSENSOR_IMPL_SITE', 0),
              mock.patch.object(overlay, 'CITSENSOR_IMPL_SHA256', hashlib.sha256(cit).hexdigest()),
              mock.patch.object(overlay, 'CITSENSOR_IMPL_FIXED_SHA256',
                                hashlib.sha256(expected_cit).hexdigest())):
            self.assertEqual(fix_citsensor_impl(bytes(cit)), bytes(expected_cit))
            with self.assertRaisesRegex(ValueError, 'citsensorservice'):
                fix_citsensor_impl(bytes(cit) + b'\x00')
            wrong = bytearray(cit)
            wrong[4] = 1
            with self.assertRaisesRegex(ValueError, 'citsensorservice'):
                fix_citsensor_impl(bytes(wrong))
            bad_insn = bytearray(cit)
            bad_insn[0:4] = (0xd503201f).to_bytes(4, 'little')
            with mock.patch.object(overlay, 'CITSENSOR_IMPL_SHA256', hashlib.sha256(bad_insn).hexdigest()):
                with self.assertRaisesRegex(ValueError, 'branch instruction'):
                    fix_citsensor_impl(bytes(bad_insn))

    def test_fastrpc_cdsp_and_mi_display_rules(self):
        ueventd = '/dev/fastrpc-adsp 0640 media system\n'
        updated = append_device_rules(ueventd, FASTRPC_CDSP_UEVENTD,
                                      '# Mainline 6.18 FastRPC CDSP devices')
        self.assertEqual(append_device_rules(updated, FASTRPC_CDSP_UEVENTD), updated)
        for rule in FASTRPC_CDSP_UEVENTD:
            self.assertEqual(updated.splitlines().count(rule), 1)
        with self.assertRaisesRegex(ValueError, 'Conflicting device rule'):
            append_device_rules('/dev/fastrpc-cdsp 0600 root root\n', FASTRPC_CDSP_UEVENTD)

        contexts = '/dev/fastrpc-adsp u:object_r:vendor_qdsp_device:s0\n'
        updated_fc = append_device_rules(contexts, FASTRPC_CDSP_FILE_CONTEXTS)
        self.assertEqual(append_device_rules(updated_fc, FASTRPC_CDSP_FILE_CONTEXTS), updated_fc)
        self.assertIn('/dev/fastrpc-cdsp', updated_fc)
        self.assertIn('vendor_qdsp_device:s0', updated_fc)
        self.assertIn('vendor_xdsp_device:s0', updated_fc)
        with self.assertRaisesRegex(ValueError, 'Conflicting device rule'):
            append_device_rules('/dev/fastrpc-cdsp-secure u:object_r:device:s0\n',
                                FASTRPC_CDSP_FILE_CONTEXTS)

        self.assertEqual(len(MI_DISPLAY_SYSFS_GENFSCON), 2)
        for rule in MI_DISPLAY_SYSFS_GENFSCON:
            self.assertTrue(rule.startswith('(genfscon sysfs "/devices/virtual/mi_display/disp_feature/disp-DSI-0/'))
            self.assertIn('vendor_sysfs_displayfeature', rule)
            self.assertNotIn('*', rule)
        policy = apply_mi_display_genfscon('; existing\n')
        self.assertEqual(apply_mi_display_genfscon(policy), policy)
        for rule in MI_DISPLAY_SYSFS_GENFSCON:
            self.assertEqual(policy.splitlines().count(rule), 1)

    def test_os402_sepolicy_allow(self):
        self.assertEqual(len(OS402_SEPOLICY_ALLOW), 6)
        init_write = '(allow init_33_0 sysfs_devices_block_33_0 (file (write)))'
        for rule in OS402_SEPOLICY_ALLOW:
            self.assertTrue(rule.startswith('(allow '))
            self.assertNotIn('*', rule)
            for forbidden in ('dac_override', 'dac_read_search', 'fowner',
                              'default_prop', 'vendor_default_prop', 'default_android_service'):
                self.assertNotIn(forbidden, rule)
            if rule != init_write:
                self.assertNotIn('write', rule)
        policy = apply_os402_sepolicy_allow('; existing\n')
        self.assertEqual(apply_os402_sepolicy_allow(policy), policy)
        for rule in OS402_SEPOLICY_ALLOW:
            self.assertEqual(policy.splitlines().count(rule), 1)
