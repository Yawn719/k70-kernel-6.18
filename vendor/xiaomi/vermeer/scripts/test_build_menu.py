# SPDX-License-Identifier: GPL-2.0-only
import os
from pathlib import Path
import pty
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[4]


class BuildMenuTest(unittest.TestCase):
    def invoke(self, *args, keys=None):
        with tempfile.TemporaryDirectory() as tmp:
            make = Path(tmp) / 'make'
            make.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\n')
            make.chmod(0o755)
            env = dict(PATH=tmp + ':' + os.environ['PATH'], JOBS='2',
                       BUILD_LOG=tmp + '/build.log')
            master, slave = pty.openpty()
            try:
                if keys is not None:
                    os.write(master, keys)
                result = subprocess.run([ROOT / 'build.sh', *args], env=env,
                                        stdin=slave if keys is not None else subprocess.DEVNULL,
                                        capture_output=True, text=True, check=True, timeout=5)
            finally:
                os.close(master)
                os.close(slave)
            return result.stdout.splitlines()

    def test_menu(self):
        debug = self.invoke(keys=b'\n')
        self.assertEqual(debug, self.invoke('--debug'))
        self.assertIn(f'OUT_DIR={ROOT}/out/debug', debug)
        self.assertIn('VERMEER_DEBUG=1', debug)
        self.assertIn('VERMEER_BOOT_LOG=1', debug)
        self.assertIn('VERMEER_KASAN=1', debug)
        release = self.invoke('ROM_ZIP=test.zip', keys=b'x\n2\n')
        self.assertEqual(release, self.invoke('--release', 'ROM_ZIP=test.zip'))
        self.assertIn(f'OUT_DIR={ROOT}/out/release', release)
        self.assertIn('VERMEER_DEBUG=0', release)
        self.assertIn('VERMEER_BOOT_LOG=0', release)
        self.assertIn('VERMEER_KASAN=0', release)
        self.assertIn('ROM_ZIP=test.zip', release)
        self.assertEqual(self.invoke(keys=b'q\n'), [])

    def test_passthrough(self):
        self.assertEqual(self.invoke(), ['-f', str(ROOT / 'build.mk'), '-j2'])
        for arg in ('help', 'verify-boot', 'VERMEER_DEBUG=1', 'VERMEER_KASAN=0'):
            self.assertEqual(self.invoke(arg, keys=b'q\n'), self.invoke() + [arg])
        args = self.invoke('--debug', 'ROM_DIR=', 'OUT_DIR=custom')
        self.assertIn('VERMEER_BOOT_LOG=0', args)
        self.assertIn('VERMEER_KASAN=1', args)
        self.assertEqual(args[-1], 'OUT_DIR=custom')

    def test_ksu(self):
        for key, mode in ((b'3\n', 'debug'), (b'4\n', 'release')):
            args = self.invoke(keys=key)
            self.assertEqual(args, self.invoke('--' + mode, '--ksu'))
            self.assertIn(f'OUT_DIR={ROOT}/out/{mode}-sukisu', args)
            self.assertIn('VERMEER_DEBUG_SU=1', args)
            self.assertIn('VERMEER_KASAN=' + ('1' if mode == 'debug' else '0'), args)
            self.assertEqual(args, self.invoke('--' + mode, '--sukisu'))
            plain = self.invoke('--' + mode, '--no-ksu')
            self.assertIn('VERMEER_DEBUG_SU=0', plain)
            self.assertIn(f'OUT_DIR={ROOT}/out/{mode}', plain)

    def test_firmware_and_kasan_cmdline(self):
        # Run the real merge and scripts/config without a ROM or cross compiler.
        for enabled, expected in [('1', ['kasan=on', 'kasan.mode=sync']),
                                  ('0', ['kasan=off'])]:
            with self.subTest(enabled=enabled), tempfile.TemporaryDirectory() as tmp:
                subprocess.run(['make', '-f', 'build.mk', '-o', 'prepare-config',
                                'config', 'kbuild=true', 'OUT_DIR=' + tmp,
                                'VERMEER_KASAN=' + enabled], cwd=ROOT, check=True)
                lines = (Path(tmp) / 'vermeer.requested').read_text().splitlines()
                cmd = next(line for line in lines if line.startswith('CONFIG_CMDLINE='))
                args = cmd.split('"')[1].split()
                self.assertEqual([a for a in args if a.startswith('msm.dpu_use_virtual_planes=')],
                                 ['msm.dpu_use_virtual_planes=1'])
                self.assertEqual([a for a in args if a.startswith('firmware_class.path=')],
                                 ['firmware_class.path=/odm/firmware,/vendor/firmware'])
                self.assertEqual([a for a in args if a.startswith(('kasan=', 'kasan.'))],
                                 expected)

    def test_split_package_selection(self):
        # Skip expensive prerequisites while exercising the actual Make recipes.
        for setting, expected in ((None, [False, True]), ('0', [False]), ('1', [True])):
            cmd = ['make', '-f', 'build.mk', '-n', '-o', 'images', '-o', str(ROOT / 'out/patch-boot'),
                   'anykernel', 'verify-boot']
            if setting is not None:
                cmd.append('VERMEER_DEBUG_SU=' + setting)
            # Exercise the defaults even when the parent make selected one variant.
            lines = subprocess.check_output(cmd, cwd=ROOT, text=True,
                                            env={'PATH': os.environ['PATH']}).splitlines()
            packages = [line.split('/')[-1].strip('\"') for line in lines
                        if line.startswith('sha256sum ') and 'AnyKernel3-' in line]
            self.assertEqual(packages, ['AnyKernel3-vermeer-debug' + ('-sukisu' if su else '')
                                        + '.zip' for su in expected])
            for script in ('anykernel.py', 'verify_boot.py'):
                self.assertEqual(['--ksu' in line for line in lines if script in line], expected)

    def test_missing_pair_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            result = subprocess.run(['make', '-f', 'build.mk', 'check-debug-su',
                                     'KSU_INIT=' + tmp + '/missing'], cwd=ROOT,
                                    capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('--no-ksu', result.stderr)
