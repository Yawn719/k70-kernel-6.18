# SPDX-License-Identifier: GPL-2.0-only
import re
import unittest

from overlay import graphics_tail, renderengine_actions


class GraphicsTest(unittest.TestCase):
    def test_board_tail(self):
        keep = '\nro.vendor.display.default_fps=120\npersist.vendor.camera.ts.beauty.enabled=0\n'
        tail = ('\ndebug.sf.disable_backpressure=1\n# Bypass libalAILDC.so (old stack)\n'
                'persist.vendor.camera.LDC.debug=192\n' + keep[1:])
        self.assertEqual(graphics_tail(tail), keep)
        self.assertEqual(graphics_tail(keep), keep)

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
