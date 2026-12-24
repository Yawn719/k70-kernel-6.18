# SPDX-License-Identifier: GPL-2.0-only
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
from tempfile import TemporaryDirectory
import unittest

from overlay import (ASSETS, disable_compress_capture, graphics_tail, patch_camera_egl_version,
                     renderengine_actions, split_frame_history_lock)


class GraphicsTest(unittest.TestCase):
    @staticmethod
    def display_library():
        tools = ASSETS.parent / 'tools/erofs'
        return subprocess.check_output(
            [tools / 'bin/dump.erofs', '--cat', '--path=/libnativedisplay.so',
             ASSETS / 'vendor-overlay.erofs'],
            env=dict(os.environ, LD_LIBRARY_PATH=str(tools / 'lib')))

    @unittest.skipUnless(shutil.which('aarch64-linux-gnu-gcc') and shutil.which('qemu-aarch64'),
                         'requires arm64 cross GCC and QEMU')
    def test_frame_history_concurrency(self):
        with TemporaryDirectory() as tmp:
            work = Path(tmp)
            (work / 'display.so').write_bytes(split_frame_history_lock(self.display_library()))
            source = Path(__file__).resolve().with_name('test_frame_history.c')
            subprocess.run(['aarch64-linux-gnu-gcc', '-static', '-pthread', '-O2',
                            source, '-o', 'frame'], cwd=work, check=True)
            subprocess.run(['qemu-aarch64', './frame'], cwd=work, check=True, timeout=20)

    def test_surface_texture_lock_order(self):
        original = self.display_library()
        patched = split_frame_history_lock(original)

        def mutex(data, offset):
            return (struct.unpack_from('<I', data, offset)[0] >> 10) & 0xfff

        # updateTexImage holds the main mutex across GL. queuePresent holds
        # ANGLE's mutex while calling addAndGetFrameTimestamps.
        main = mutex(patched, 0x19ce4)
        self.assertEqual(main, 0x80)
        self.assertEqual(mutex(patched, 0x19d54), main)
        self.assertEqual(mutex(original, 0x1b27c), main)
        sites = (0x1ae28, 0x1afe0, 0x1b27c, 0x1b2c4, 0x1b304, 0x1b4a0)
        self.assertEqual({mutex(patched, i) for i in sites}, {0x30})
        changed = {i & ~3 for i, (a, b) in enumerate(zip(original, patched, strict=True))
                   if a != b}
        self.assertEqual(changed, set(sites))
        for invalid in (patched, original[:-1], b''):
            with self.assertRaises(ValueError):
                split_frame_history_lock(invalid)

    @staticmethod
    def egl_library():
        tools = ASSETS.parent / 'tools/erofs'
        return subprocess.check_output(
            [tools / 'bin/dump.erofs', '--cat', '--path=/libEGL.so',
             ASSETS / 'vendor-overlay.erofs'],
            env=dict(os.environ, LD_LIBRARY_PATH=str(tools / 'lib')))

    def test_camera_egl_version(self):
        original = self.egl_library()
        patched = patch_camera_egl_version(original)
        ph_off = 64 + 2 * 56
        self.assertEqual(struct.unpack_from('<QQ', patched, ph_off + 32), (0x2116c, 0x2116c))
        self.assertEqual(struct.unpack_from('<I', patched, 0x2781c)[0], 0x1400464b)
        self.assertEqual(
            struct.unpack_from('<9I', patched, 0x39148),
            (0xf0000089, 0x39436129, 0x7100053f, 0x54000081,
             0xb0fffea0, 0x9110d400, 0x17ffb9a5, 0x39442008, 0x17ffb9ae),
        )
        changed = {i for i, (a, b) in enumerate(zip(original, patched, strict=True)) if a != b}
        self.assertTrue(changed <= (
            set(range(ph_off + 32, ph_off + 48)) |
            set(range(0x2781c, 0x27820)) |
            set(range(0x39148, 0x3916c))
        ))
        for invalid in (patched, original[:-1], b''):
            with self.assertRaises(ValueError):
                patch_camera_egl_version(invalid)

    def test_board_tail(self):
        keep = '\nro.vendor.display.default_fps=120\npersist.vendor.camera.ts.beauty.enabled=0\n'
        tail = ('\ndebug.sf.disable_backpressure=1\n'
                '# Disable MIUI LiveShot (EGL_YUV_BUFFER_EXT unsupported on Route-B ANGLE)\n'
                'ro.product.camera.livephoto.support=5\n'
                '# Bypass libalAILDC.so (old stack)\n'
                'persist.vendor.camera.LDC.debug=192\n' + keep[1:])
        self.assertEqual(graphics_tail(tail), keep)
        self.assertEqual(graphics_tail(keep), keep)

    def test_disable_compress_capture(self):
        with TemporaryDirectory() as tmp:
            prop = Path(tmp) / 'build.prop'
            prop.write_text(
                'vendor.audio.compress_capture.enabled=true\n'
                'vendor.audio.compress_capture.aac=true\n'
                'vendor.audio.feature.compress_in.enable=true\n'
                'vendor.audio.feature.compress_meta_data.enable=true\n'
            )
            disable_compress_capture(prop)
            self.assertEqual(
                prop.read_text(),
                'vendor.audio.compress_capture.enabled=false\n'
                'vendor.audio.compress_capture.aac=false\n'
                'vendor.audio.feature.compress_in.enable=false\n'
                'vendor.audio.feature.compress_meta_data.enable=true\n',
            )
            with self.assertRaises(ValueError):
                disable_compress_capture(prop)

    def test_renderengine_selection(self):
        # Evaluate init's property conditions and expand defaults in command order.
        def select(overrides):
            props = {
                'ro.hardware.egl': 'angle', 'ro.hardware.vulkan': 'freedreno',
                'ro.hwui.use_vulkan': 'true',
                'ro.build.version.incremental': 'OS4.0.2.0.XNKCNXM',
                'ro.vendor.build.version.incremental': 'OS4.0.2.0.XNKCNXM',
                **overrides,
            }
            for event in ('on early-init', 'on init'):
                # Conditions see the properties at event dispatch. Commands see
                # earlier writes, including those from the same event.
                snapshot = props.copy()
                for action in renderengine_actions().strip().split('\n\n'):
                    header, *commands = action.splitlines()
                    trigger, *conditions = header.split(' && property:')
                    if trigger != event:
                        continue
                    required = (c.split('=') for c in conditions)
                    if any(snapshot.get(k) != v for k, v in required):
                        continue
                    for command in commands:
                        match = re.fullmatch(r'    setprop (\S+) \${\1:-(\w+)}', command)
                        self.assertIsNotNone(match)
                        key, default = match.groups()
                        props[key] = props.get(key) or default
            return (props.get('debug.renderengine.backend'),
                    props.get('debug.renderengine.graphite_desktop_optin'))

        self.assertEqual(select({}), ('default', 'true'))
        self.assertEqual(select({'debug.renderengine.backend': 'skiavkthreaded'}),
                         ('skiavkthreaded', 'true'))
        self.assertEqual(select({'debug.renderengine.graphite_desktop_optin': 'false'}),
                         ('skiavkthreaded', 'false'))
        for version in ('ro.build.version.incremental', 'ro.vendor.build.version.incremental'):
            self.assertEqual(select({version: 'OS4.0.3.0.XNKCNXM'}), ('skiavkthreaded', None))
        for key in ('ro.hardware.egl', 'ro.hardware.vulkan', 'ro.hwui.use_vulkan'):
            self.assertEqual(select({key: 'other'}), (None, None))
