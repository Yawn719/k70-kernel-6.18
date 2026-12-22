# SPDX-License-Identifier: GPL-2.0-only
from pathlib import Path
import hashlib
import re
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ET


RECOVERY = Path(__file__).resolve().parents[1] / 'recovery'


class SkywardTest(unittest.TestCase):
    def test_ota_entry_point(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            engine = root / 'update_engine_sideload'
            original = root / 'update_engine_sideload.vermeer'
            wrapper = (RECOVERY / 'vermeer-ota.sh').read_bytes()
            (root / 'vermeer-ota.sh').write_bytes(wrapper)
            (root / 'device.toml').touch()
            script = (RECOVERY / 'vermeer-skyward.sh').read_text()
            script = script.replace('/system/bin/', './').replace('/skyward/', './')
            script = script.replace('cp /vermeer-ota.sh', 'cp ./vermeer-ota.sh')
            digest = hashlib.sha256(b'tested').hexdigest()
            entry = root / 'entry'
            entry.write_text(re.sub(r'expected=[0-9a-f]{64}', 'expected=' + digest, script))
            engine.write_bytes(b'unknown')
            engine.chmod(0o755)
            subprocess.run(['sh', entry], cwd=root, check=True)
            self.assertEqual(engine.read_bytes(), b'unknown')
            self.assertFalse(original.exists())
            engine.write_bytes(b'tested')
            for _ in range(2):
                subprocess.run(['sh', entry], cwd=root, check=True)
                self.assertEqual(original.read_bytes(), b'tested')
                self.assertEqual(engine.read_bytes(), wrapper)
                self.assertTrue(engine.stat().st_mode & 0o111)

    def test_ota_writeback(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            script = (RECOVERY / 'vermeer-ota.sh').read_text()
            for prefix in ('/system/bin/', '/skyward/', '/dev/block/by-name/', '/sys/class/block/'):
                script = script.replace(prefix, './')
            script = script.replace('[ -b ', '[ -f ').replace('blockdev ', './mock-blockdev ')
            entry = root / 'wrapper'
            entry.write_text('getprop() { echo "$current"; }\n' + script)
            engine = root / 'update_engine_sideload.vermeer'
            engine.write_text(r'''#!/bin/sh
printf '%s\n' "$@"
cat plan >&2
exit "$code"
''')
            engine.chmod(0o755)
            tool = root / 'mock-blockdev'
            tool.write_text('''#!/bin/sh
case $1 in
    --getro) cat "$2" ;;
    --setrw) echo "${2##*/}" >> changed; echo 0 > "$2" ;;
esac
''')
            tool.chmod(0o755)
            parts = ('recovery', 'boot', 'init_boot', 'vendor_boot')
            for slot in 'ab':
                for part in parts:
                    name = f'{part}_{slot}'
                    node = root / ('node_' + name)
                    node.mkdir()
                    (node / 'uevent').write_text(f'PARTNAME={name}\n')
                    (root / name).symlink_to(node / node.name)

            def run(source='B', target='A', current='_b', code=0, success=True):
                plan = f'source_slot: {source}\ntarget_slot: {target}\n' * 2
                if success:
                    plan += '[INFO] Update successfully applied, waiting to reboot.\n'
                (root / 'plan').write_text(plan)
                (root / 'changed').write_text('')
                args = ['--payload=file:///sideload/package.zip', '--headers=one two']
                result = subprocess.run(['sh', entry, *args], cwd=root, text=True,
                                        env={'current': current, 'code': str(code), 'PATH': '/usr/bin:/bin'},
                                        capture_output=True, timeout=5)
                self.assertEqual(result.returncode, code, result.stderr)
                self.assertEqual(result.stdout.splitlines(), args)
                self.assertIn(plan, result.stderr)
                self.assertFalse(list(root.glob('.ota-*')))
                return (root / 'changed').read_text().splitlines()

            for slot in 'ab':
                for part in parts:
                    (root / f'{part}_{slot}').write_text('1\n')
            self.assertEqual(run(code=7), [])
            self.assertEqual(run(success=False), [])
            self.assertEqual(run(current='_a'), [])
            self.assertEqual(run(target='A\ntarget_slot: B'), [])
            last = root / 'node_vendor_boot_a/uevent'
            last.write_text('PARTNAME=misc\n')
            self.assertEqual(run(), [])
            last.write_text('PARTNAME=vendor_boot_a\n')
            self.assertEqual(run(), ['node_' + part + '_a' for part in parts])
            self.assertEqual(run(), [])
            self.assertEqual(run('A', 'B', '_a'), ['node_' + part + '_b' for part in parts])

    def test_manifest(self):
        root = ET.parse(RECOVERY / 'vermeer-keymint.xml').getroot()
        self.assertEqual(root.get('type'), 'framework')
        self.assertEqual({name.text for name in root.iter('fqname')}, {
            'IKeyMintDevice/default', 'IRemotelyProvisionedComponent/default',
            'ISharedSecret/default', 'ISecureClock/default',
        })

    def test_builtin_drivers(self):
        for module in (b'qca_cld3_kiwi_v2', b'kiwi_v2'):
            with self.subTest(module=module):
                self.check_profile(module)

    def check_profile(self, module):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'device.toml'
            path.write_bytes(b'[modules]\r\nload = ["goodix_core", "xiaomi_touch"]\r\n'
                             b'[touch]\r\nwrites = [{ path = "enable_touch_raw" }]\r\n'
                             b'[wlan]\r\nmodules = ["' + module + b'"]\r\n'
                             b'writes = [{ path = "/sys/kernel/cnss/fs_ready" }]\r\n'
                             b'interface = "wlan0"\r\n'
                             b'supplicant = "/vendor/bin/hw/wpa_supplicant"\r\n')
            script = (RECOVERY / 'vermeer-skyward.sh').read_text()
            entry = Path(tmp) / 'vermeer-skyward.sh'
            entry.write_text(script.replace('/skyward/', './').replace('/system/bin/', './'))
            for _ in range(2):
                subprocess.run(['sh', entry], check=True, cwd=tmp)
                self.assertTrue((Path(tmp) / 'vermeer-wifi').stat().st_mode & 0o111)
                self.assertEqual(path.read_text().splitlines(), [
                    '[modules]', 'load = []', '[touch]', 'writes = [{ path = "enable_touch_raw" }]',
                    '[wlan]', 'modules = []', 'writes = []', 'interface = "wlan0"',
                    'supplicant = "./vermeer-wifi"',
                ])

    def test_stage_without_vendor_mappings(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            script = (RECOVERY / 'vermeer-skyward.sh').read_text()
            for prefix in ('/system/bin/', '/mnt/system/', '/vendor/', '/apex/', '/skyward/'):
                script = script.replace(prefix, '.' + prefix)
            entry = root / 'vermeer-skyward.sh'
            entry.write_text(script)
            for folder in ('system/bin', 'mnt/system/system/lib64', 'vendor/bin/hw',
                           'vendor/lib64', 'apex/com.android.vndk.v33/lib64', 'skyward'):
                (root / folder).mkdir(parents=True)
            (root / 'apex/com.android.vndk.v33/lib64/libbase.so').touch()
            linker = root / 'system/bin/linker64'
            linker.write_text('''#!/bin/sh
case "$2" in
    ./vendor/*) echo 'libwifi.so => ./vendor/lib64/libwifi.so (0x1)' ;;
    *) test -f "${2%/*}/libwifi.so" ;;
esac
''')
            linker.chmod(0o755)
            binary = './vendor/bin/hw/wpa_supplicant'
            (root / binary).write_text('#!/bin/sh\necho "$LD_LIBRARY_PATH $*"\n')
            (root / binary).chmod(0o755)
            cmd = ['sh', entry, binary]
            # Missing dependencies must not publish a partial executable.
            self.assertNotEqual(subprocess.run(cmd, cwd=tmp, capture_output=True).returncode, 0)
            self.assertEqual(list((root / 'skyward').iterdir()), [])
            (root / 'vendor/lib64/libwifi.so').touch()
            subprocess.run(cmd, cwd=tmp, check=True)
            (root / 'vendor').rename(root / 'unmounted')
            wrapper = root / 'skyward/vermeer-wifi'
            wrapper.write_text(script)
            result = subprocess.check_output(['sh', wrapper, '-i', 'wlan0'], cwd=tmp, text=True)
            self.assertEqual(result.strip(), './skyward/vermeer-wpa_supplicant:/system/lib64 -i wlan0')

    def test_vndk_cold_boot(self):
        # Exercise the switch with fake mounts and loop devices only.
        script = (RECOVERY / 'vermeer-skyward.sh').read_text()
        function = script[script.index('move_vndk_to_ram()'):script.index('if [ "${1:-}"')]
        for prefix in ('/mnt/system_ext/', '/sys/', '/skyward/', '/proc/'):
            function = function.replace(prefix, '.' + prefix)
        function = function.replace('apex=/apex/', 'apex=./apex/')
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for folder in ('mnt/system_ext/apex', 'apex/com.android.vndk.v33/lib64',
                           'sys/block/loop7/loop', 'skyward', 'proc'):
                (root / folder).mkdir(parents=True)
            (root / 'proc/mounts').write_text('/dev/block/loop7 ./apex/com.android.vndk.v33 ext4 ro,seclabel 0 0\n')
            (root / 'apex/com.android.vndk.v33/lib64/libbase.so').touch()
            src = './mnt/system_ext/apex/com.android.vndk.v33.apex'
            (root / src).write_bytes(b'apex')
            loop = root / 'sys/block/loop7/loop'
            (loop / 'offset').write_text('4096')
            (loop / 'sizelimit').write_text('47411200')
            (loop / 'autoclear').write_text('0')
            mocks = '''set -eu
losetup() {
    echo "loop $*" >> calls
    case "$1:$2" in
        -r:-f) echo /dev/block/loop8 ;;
        -d:/dev/block/loop7) echo 1 > "$sys/autoclear" ;;
    esac
}
mount() {
    echo "mount $*" >> calls
    mkdir -p "$6/lib64"
    touch "$6/lib64/libbase.so"
}
umount() {
    echo "umount $*" >> calls
    rm "$1/lib64/libbase.so"
    rmdir "$1/lib64"
}
'''
            cmd = ['sh', '-c', mocks + function + '\nmove_vndk_to_ram']
            (loop / 'backing_file').write_text('unrelated.apex')
            subprocess.run(cmd, check=True, cwd=tmp)
            self.assertFalse((root / 'calls').exists())
            (loop / 'backing_file').write_text(src)
            subprocess.run(cmd, check=True, cwd=tmp)
            calls = (root / 'calls').read_text().splitlines()
            self.assertIn('-o 4096 -S 47411200', calls[0])
            self.assertLess(calls.index('loop -d /dev/block/loop7'),
                            calls.index('umount ./apex/com.android.vndk.v33'))
            self.assertIn('mount -t ext4 -o ro,noload /dev/block/loop8 ./apex/com.android.vndk.v33', calls)
            self.assertEqual(list((root / 'skyward').iterdir()), [])

    def test_manifest_before_decryption(self):
        script = (RECOVERY / 'vermeer-skyward.sh').read_text()
        start = script.index('        if [ ! -s "$manifest" ]')
        publish = script[start:script.index('        [ -c /dev/binderfs/', start)]
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'stage').mkdir()
            target = root / 'manifest.xml'
            setup = 'set -eu; stage=stage; manifest=manifest.xml; export TMPDIR=./missing\n'

            def run(mock=''):
                return subprocess.run(['sh', '-c', setup + mock + publish], cwd=root,
                                      capture_output=True)

            # A failed rename must not expose an empty file to servicemanager.
            self.assertNotEqual(run('mv() { return 1; }\n').returncode, 0)
            self.assertFalse(target.exists())
            ET.parse(root / 'stage/manifest.xml')
            target.touch()
            run().check_returncode()
            self.assertEqual(ET.parse(target).getroot().get('type'), 'framework')
            existing = b'<manifest version="1.0" type="framework"/>'
            target.write_bytes(existing)
            run().check_returncode()
            self.assertEqual(target.read_bytes(), existing)

    def test_boot_hal_namespace(self):
        rc = (RECOVERY / 'vermeer-skyward.rc').read_text()
        self.assertIn('service vermeer-boot-hal /skyward/vermeer-boot/busybox '
                      'unshare -m --propagation slave /system/bin/sh /vermeer-skyward.sh boot-hal', rc)
        script = (RECOVERY / 'vermeer-skyward.sh').read_text()
        # No real namespace or mount operations on the host.
        script = script.replace('/proc/self/mountinfo', 'mountinfo')
        script = script.replace('/system/lib64/hw/', './').replace('/skyward/', './')
        mocks = '''readlink() { cat "${1#/proc/}"; }
umount() {
    echo "$1" >> calls
    [ ! -f busy ] || return 1
    [ ! -f retained ] || return 0
    awk -v path="$1" '$5 != path' mountinfo > next
    mv next mountinfo
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for folder in ('self/ns', '1/ns', 'vermeer-boot'):
                (root / folder).mkdir(parents=True)
            (root / '1/ns/mnt').write_text('init')
            (root / 'android.hardware.boot@1.0-impl-1.2-qti.so').touch()
            busybox = root / 'vermeer-boot/busybox'
            busybox.write_text('#!/bin/sh\n[ "$1" = awk ] || exit 127\necho awk >> applets\nexec "$@"\n')
            busybox.chmod(0o755)
            hal = root / 'vermeer-boot/boot-hal'
            hal.write_text('#!/bin/sh\necho started >> calls\n')
            hal.chmod(0o755)
            mounts = ('1 1 0:2 / / rw master:1 - rootfs\n'
                      '2 1 253:5 / /vendor ro - erofs\n'
                      '3 2 259:35 / /vendor/firmware ro - vfat\n'
                      '4 2 259:35 / /vendor/firmware_mnt ro - vfat\n'
                      '5 1 7:0 / /apex/com.android.vndk.v33 ro - ext4 /dev/block/loop0 ro\n'
                      '6 1 253:4 / /mnt/system_ext ro - erofs\n')
            cmd = ['sh', '-c', mocks + script, 'stage', 'boot-hal']
            calls = root / 'calls'
            ns = root / 'self/ns/mnt'
            info = root / 'mountinfo'
            ns.write_text('init')
            info.write_text(mounts)
            self.assertNotEqual(subprocess.run(cmd, cwd=root).returncode, 0)
            ns.write_text('isolated')
            info.write_text(mounts.replace('master:', 'shared:'))
            self.assertNotEqual(subprocess.run(cmd, cwd=root).returncode, 0)
            self.assertFalse(calls.exists())
            info.write_text(mounts)
            (root / 'busy').touch()
            self.assertNotEqual(subprocess.run(cmd, cwd=root).returncode, 0)
            self.assertEqual(calls.read_text().splitlines(), ['/vendor/firmware'])
            (root / 'busy').unlink()
            calls.unlink()
            subprocess.run(cmd, cwd=root, check=True)
            subprocess.run(cmd, cwd=root, check=True)
            self.assertIn('awk', (root / 'applets').read_text().splitlines())
            self.assertEqual(calls.read_text().splitlines(), [
                '/vendor/firmware', '/vendor/firmware_mnt', '/vendor',
                '/apex/com.android.vndk.v33', '/mnt/system_ext', 'started', 'started'])
            # Restart after Skyward switched to RAM.
            info.write_text(mounts.replace('7:0', '7:8').replace('loop0', 'loop1'))
            calls.unlink()
            subprocess.run(cmd, cwd=root, check=True)
            self.assertEqual(calls.read_text().splitlines()[-3:], [
                '/apex/com.android.vndk.v33', '/mnt/system_ext', 'started'])
            # A busy inherited APEX must prevent startup and further unmounts.
            info.write_text(''.join(mounts.splitlines(keepends=True)[4:]))
            calls.unlink()
            (root / 'busy').touch()
            self.assertNotEqual(subprocess.run(cmd, cwd=root).returncode, 0)
            self.assertEqual(calls.read_text().splitlines(), ['/apex/com.android.vndk.v33'])

            # Boot HAL must release its private F2FS mount before starting.
            metadata = '80 54 259:0 / /metadata ro - f2fs /dev/block/sda16 ro\n'
            calls.unlink()
            info.write_text(metadata)
            self.assertNotEqual(subprocess.run(cmd, cwd=root).returncode, 0)
            self.assertEqual(calls.read_text().splitlines(), ['/metadata'])
            (root / 'busy').unlink()
            calls.unlink()
            # Reject a stale mount even when umount reports success.
            info.write_text(metadata)
            (root / 'retained').touch()
            self.assertNotEqual(subprocess.run(cmd, cwd=root).returncode, 0)
            self.assertEqual(calls.read_text().splitlines(), ['/metadata'])
            (root / 'retained').unlink()
            calls.unlink()
            info.write_text(mounts + metadata)
            subprocess.run(cmd, cwd=root, check=True)
            self.assertEqual(calls.read_text().splitlines()[-2:], ['/metadata', 'started'])
            self.assertNotIn(' /metadata ', info.read_text())

            # Skyward removes these dm devices before launching update-binary.
            logical = ['/vendor_dlkm', '/system_dlkm', '/mnt/mi_ext', '/mnt/mi_product',
                       '/mnt/system', '/mnt/product', '/odm']
            data = '90 54 253:9 / /data rw - f2fs /dev/block/dm-9 rw\n'
            dlkm = '82 54 253:3 / /system_dlkm ro - erofs /dev/block/dm-3 ro\n'
            info.write_text(dlkm + data)
            calls.unlink()
            (root / 'retained').touch()
            self.assertNotEqual(subprocess.run(cmd, cwd=root).returncode, 0)
            self.assertEqual(calls.read_text().splitlines(), ['/system_dlkm'])
            (root / 'retained').unlink()
            calls.unlink()
            info.write_text(data + ''.join(
                f'{70+i} 54 253:{i} / {path} ro - erofs /dev/block/dm-{i} ro\n'
                for i, path in enumerate(logical)))
            subprocess.run(cmd, cwd=root, check=True)
            self.assertEqual(calls.read_text().splitlines(), logical + ['started'])
            self.assertEqual(info.read_text(), data)

    def test_boot_control_after_unmount(self):
        script = (RECOVERY / 'vermeer-skyward.sh').read_text()
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for prefix in ('/system/', '/skyward/', '/dev/', '/vendor/', '/mnt/'):
                # Replace absolute paths without rewriting /mnt/system/system.
                script = re.sub(r'(?<![\w/])' + prefix, '.' + prefix, script)
            script = script.replace('[ -c ./dev/binderfs/hwbinder ]', '[ -f ./dev/binderfs/hwbinder ]')
            script = script.replace('cp /vermeer-boot-busybox', 'cp ./vermeer-boot-busybox')
            entry = root / 'stage.sh'
            entry.write_text(script)
            for name in ('system/etc/vintf', 'system/bin', 'skyward', 'dev/binderfs',
                         'mnt/system/system/lib64', 'mnt/system/system/etc/selinux',
                         'mnt/system_ext/bin', 'vendor/bin/hw'):
                (root / name).mkdir(parents=True)
            for name in ('vermeer-boot-busybox', 'dev/binderfs/hwbinder', 'mnt/system_ext/bin/hwservicemanager',
                         'vendor/bin/hw/android.hardware.boot@1.2-service',
                         'mnt/system/system/etc/selinux/plat_hwservice_contexts',
                         'mnt/system/system/lib64/android.hidl.token@1.0.so'):
                (root / name).touch()
            linker = root / 'system/bin/linker64'
            linker.write_text('#!/bin/sh\nif [ "$1" = --list ]; then test -x "$2"; else test -x "$1"; fi\n')
            linker.chmod(0o755)
            cmd = ['sh', entry, 'hwmanager']
            self.assertNotEqual(subprocess.run(cmd, cwd=root, capture_output=True).returncode, 0)
            self.assertFalse((root / 'skyward/vermeer-boot').exists())
            (root / 'mnt/system/system/lib64/libc++.so').touch()
            subprocess.run(cmd, cwd=root, check=True)
            manifest = ET.parse(root / 'system/etc/vintf/manifest.xml')
            self.assertEqual({n.text for n in manifest.iter('fqname')}, {
                '@1.2::IServiceManager/default', '@1.0::ITokenManager/default',
                '@1.2::IBootControl/default',
            })
            self.assertTrue((root / 'skyward/vermeer-boot/boot-hal').stat().st_mode & 0o111)
            self.assertTrue((root / 'skyward/vermeer-boot/busybox').stat().st_mode & 0o111)
            (root / 'mnt').rename(root / 'unmounted')
            (root / 'vendor').rename(root / 'unmounted-vendor')
            subprocess.run(cmd, cwd=root, check=True)
