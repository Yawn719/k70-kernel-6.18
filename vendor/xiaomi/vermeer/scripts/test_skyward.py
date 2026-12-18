# SPDX-License-Identifier: GPL-2.0-only
from pathlib import Path
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ET


RECOVERY = Path(__file__).resolve().parents[1] / 'recovery'


class SkywardTest(unittest.TestCase):
    def test_manifest(self):
        root = ET.parse(RECOVERY / 'vermeer-keymint.xml').getroot()
        self.assertEqual(root.get('type'), 'framework')
        self.assertEqual({name.text for name in root.iter('fqname')}, {
            'IKeyMintDevice/default', 'IRemotelyProvisionedComponent/default',
            'ISharedSecret/default', 'ISecureClock/default',
        })

    def test_builtin_drivers(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'device.toml'
            path.write_bytes(b'[modules]\r\nload = ["goodix_core", "xiaomi_touch"]\r\n'
                             b'[touch]\r\nwrites = [{ path = "enable_touch_raw" }]\r\n'
                             b'[wlan]\r\nmodules = ["qca_cld3_kiwi_v2"]\r\n'
                             b'writes = [{ path = "/sys/kernel/cnss/fs_ready" }]\r\n'
                             b'interface = "wlan0"\r\n')
            script = (RECOVERY / 'vermeer-skyward.sh').read_text()
            for _ in range(2):
                subprocess.run(['sh', '-c', script.replace('/skyward/device.toml', 'device.toml')],
                               check=True, cwd=tmp)
                self.assertEqual(path.read_text().splitlines(), [
                    '[modules]', 'load = []', '[touch]', 'writes = [{ path = "enable_touch_raw" }]',
                    '[wlan]', 'modules = []', 'writes = []', 'interface = "wlan0"',
                ])
