# SPDX-License-Identifier: GPL-2.0-only
import unittest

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
