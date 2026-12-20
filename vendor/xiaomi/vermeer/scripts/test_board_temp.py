# SPDX-License-Identifier: GPL-2.0-only
import shutil
import subprocess
import unittest
from pathlib import Path

from check_board_temp import INPUTS, diagnose


class BoardTempTests(unittest.TestCase):
    def test_sensor_inputs(self):
        ready = 'daemon=running\nboard_sensor=VIRTUAL-SENSOR0\nboard_sensor_temp=32500\n'
        ready += ''.join(f'{name}=31000\n' for name in INPUTS)
        self.assertEqual(diagnose(ready), [])
        missing = ready.replace('quiet_therm=31000\n', '').replace('32500', '')
        errors = diagnose(missing)
        self.assertEqual(len(errors), 2)
        self.assertIn('0x144', errors[0])
        self.assertIn('board_sensor_temp', errors[1])
        self.assertEqual(len(diagnose(ready.replace('31000', '-273000'))), 7)
        self.assertTrue(diagnose(ready.replace('running', 'stopped')))

    @unittest.skipUnless(shutil.which('fdtget'), 'requires device-tree tools')
    def test_adc_wiring(self):
        tree = Path(__file__).resolve().parents[4] / 'vermeer-assets/vermeer.dtb'

        def cells(node, prop):
            data = subprocess.check_output(['fdtget', '-t', 'x', tree, node, prop], text=True)
            return [int(x, 16) for x in data.split()]

        adc = '/soc/spmi@c400000/pmic@0/adc@9000'
        self.assertEqual(cells(adc, 'reg'), [0x9000, 0x9100])
        self.assertEqual(cells(adc, 'interrupts'), [0, 0x90, 1, 1, 0, 0x91, 1, 1])
        for name, channel in INPUTS.items():
            if channel is None:
                continue
            sensor = '/' + name.replace('_', '-') + '-sensor'
            child = f'{adc}/channel@{channel:x}'
            self.assertEqual(cells(child, 'reg'), [channel])
            self.assertEqual(cells(child, 'qcom,hw-settle-time'), [200])
            self.assertEqual(cells(child, 'qcom,ratiometric'), [])
            self.assertEqual(cells(child, 'qcom,pre-scaling'), [1, 1])
            self.assertEqual(cells(sensor, 'io-channels'), cells(adc, 'phandle') + [channel])
            self.assertEqual(cells('/thermal-zones/' + name, 'thermal-sensors'),
                             cells(sensor, 'phandle'))
