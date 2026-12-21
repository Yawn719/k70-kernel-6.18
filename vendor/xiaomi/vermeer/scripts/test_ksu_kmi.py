# SPDX-License-Identifier: GPL-2.0-only
import hashlib
import lzma
from pathlib import Path
import shlex
import struct
import subprocess
import tempfile
import unittest

from anykernel import compress_payloads
from prepare_init_boot import kmi, same_ksu_kmi

BOARD = Path(__file__).resolve().parents[1]
RELEASE = '6.18.68-android17-6-4k-vermeer-v1'


class PayloadTest(unittest.TestCase):
    def test_xz_round_trip(self):
        originals = {'Image': b'kernel', 'overlay.lz4': b'overlay', 'vermeer.dtb': b'dtb'}
        data = originals.copy()
        compress_payloads(data)
        self.assertEqual(set(data), {name + '.xz' for name in originals} | {'payloads.sha256'})
        checks = {}
        for line in data['payloads.sha256'].decode().splitlines():
            digest, name = line.split()
            checks[name] = digest
        for name, body in originals.items():
            self.assertEqual(lzma.decompress(data[name + '.xz'], format=lzma.FORMAT_XZ), body)
            self.assertEqual(checks[name], hashlib.sha256(body).hexdigest())


class KernelSuKmiTest(unittest.TestCase):
    def test_build_rom_input(self):
        for version, matches in [('6.18.65-android17-6-4k', True), ('6.18.100-android17-6', True),
                                 ('6.18.65-android17-60', False), ('6.18.65-android16-6', False),
                                 ('5.15.202-android13-5.15', False)]:
            with self.subTest(version=version):
                self.assertEqual(same_ksu_kmi(f'vermagic={version} SMP aarch64\0'.encode(), RELEASE), matches)
        with self.assertRaises(ValueError):
            same_ksu_kmi(b'vermagic=6.18.65-4k SMP aarch64\0', RELEASE)


class RecoveryKernelSuTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.patcher = Path(tmp.name) / 'patch-boot'
        fdt = BOARD.parents[2] / 'scripts/dtc/libfdt'
        sources = [fdt / f'{name}.c' for name in ('fdt', 'fdt_ro', 'fdt_rw', 'fdt_wip')]
        subprocess.run(['cc', '-I', fdt, BOARD / 'scripts/native/patch_boot.c', *sources, '-o', cls.patcher], check=True)

    def make_module(self, path, release):
        # The matching decoy precedes the real entry to catch whole-file scans.
        source = f'''
const char decoy[] __attribute__((section(".decoy"))) = "vermagic={RELEASE} SMP aarch64";
const char info[] __attribute__((section(".modinfo"))) = "vermagic={release} SMP aarch64";
'''
        subprocess.run(['cc', '-c', '-x', 'c', '-o', path, '-'], input=source, text=True, check=True)
        with path.open('r+b') as module:
            module.seek(18)  # e_machine. The fixture has no executable code.
            module.write(struct.pack('<H', 183))  # EM_AARCH64
        return path.read_bytes()

    def patch(self, root, release, packaged, stock_init):
        tools = root / 'tools'
        ramdisk = root / 'ramdisk'
        tools.mkdir()
        ramdisk.mkdir()
        (ramdisk / 'init').write_bytes(b'old wrapper')
        (ramdisk / 'init.real').write_bytes(stock_init)
        (ramdisk / 'ksu_config').write_bytes(b'old config')
        module = self.make_module(ramdisk / 'kernelsu.ko', release)
        (root / 'target.kmi').write_text(kmi(RELEASE) + '\n')
        raw = {'Image': b'kernel', 'overlay.lz4': b'overlay', 'vermeer.dtb': b'dtb'}
        for name, body in raw.items():
            (root / name).write_bytes(body)
        (root / 'payloads.sha256').write_text(''.join(
            f'{hashlib.sha256(body).hexdigest()}  {name}\n' for name, body in raw.items()))
        (root / 'stock-init.sha256').write_text(hashlib.sha256(b'original init').hexdigest()
                                               + '  saved-init\n')
        if packaged:
            (root / 'ksuinit').write_bytes(b'new wrapper')
            (root / 'kernelsu.ko').write_bytes(b'new module')

        # Run the real patch script and ELF reader with file-backed CPIO entries.
        magiskboot = tools / 'magiskboot'
        magiskboot.write_text('''#!/bin/sh
set -e
[ "$1" = cpio ] || exit 0
shift 2
for action do
    set -- $action
    case "$1" in
        exists) test -e "ramdisk/$2" ;;
        extract) cp "ramdisk/$2" "$3" ;;
        rm) rm -f "ramdisk/$2" ;;
        mv) mv "ramdisk/$2" "ramdisk/$3" ;;
        add) case "$3" in */*) ;; *) cp "$4" "ramdisk/$3" ;; esac ;;
        test|mkdir) ;;
        *) exit 1 ;;
    esac
done
''')
        patcher = tools / 'patch-boot'
        patcher.write_text(f'''#!/bin/sh
if [ "$#" -gt 0 ]; then exec {shlex.quote(str(self.patcher))} "$@"; fi
touch prepared
''')
        magiskboot.chmod(0o755)
        patcher.chmod(0o755)
        result = subprocess.run(['sh', BOARD / 'anykernel/tools/patch.sh'], cwd=root,
                                capture_output=True, text=True)
        return result, module

    def test_installed_module_policy(self):
        cases = [('6.18.100-android17-6', True, b'original init', 'preserve'),
                 ('6.18.65-android17-60', False, b'original init', 'remove'),
                 ('6.18.65-android17-60', True, b'original init', 'replace'),
                 ('6.18.65-4k', False, b'original init', 'remove'),
                 ('6.18.65-4k', True, b'original init', 'replace'),
                 ('6.18.65-4k', True, b'different ROM init', 'abort')]
        for release, packaged, stock_init, action in cases:
            with self.subTest(release=release, action=action), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                result, old_module = self.patch(root, release, packaged, stock_init)
                self.assertEqual(result.returncode == 0, action != 'abort', result.stderr)
                self.assertEqual((root / 'prepared').exists(), action != 'abort')
                expected = {
                    'preserve': (b'old wrapper', stock_init, old_module, b'old config'),
                    'remove': (b'original init', None, None, None),
                    'replace': (b'new wrapper', b'original init', b'new module', None),
                    'abort': (b'old wrapper', stock_init, old_module, b'old config'),
                }
                for name, contents in zip(('init', 'init.real', 'kernelsu.ko', 'ksu_config'), expected[action]):
                    path = root / 'ramdisk' / name
                    self.assertEqual(path.read_bytes() if path.exists() else None, contents, name)

    def test_truncated_section_table_has_no_release(self):
        with tempfile.TemporaryDirectory() as tmp:
            module = Path(tmp) / 'kernelsu.ko'
            body = self.make_module(module, RELEASE)
            module.write_bytes(body[:-1])
            result = subprocess.run([self.patcher, '--module-release', module], capture_output=True, check=True)
            self.assertEqual(result.stdout, b'')
