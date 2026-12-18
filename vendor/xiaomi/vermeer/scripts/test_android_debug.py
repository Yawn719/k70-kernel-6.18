# SPDX-License-Identifier: GPL-2.0-only
"""Simulate a local ADB transport without contacting hardware."""
import subprocess
import unittest
from unittest.mock import patch

from android_debug import run


class AndroidDebugTests(unittest.TestCase):
    def setUp(self):
        self.answers = ['device1', 'vermeer', 'userdebug', '1', '2000', '/system/xbin/su']
        for name in ('check_output', 'run'):
            mocked = patch('android_debug.subprocess.' + name)
            setattr(self, "mock_" + name, mocked.start())
            self.addCleanup(mocked.stop)
        self.mock_check_output.side_effect = lambda *a, **kw: self.answers.pop(0)

    def test_user_build(self):
        self.answers[2:4] = ['user', '0']
        with self.assertRaisesRegex(RuntimeError, 'userdebug'):
            run(['adb'], 'adb-root')
        self.mock_run.assert_not_called()

    def test_wrong_device(self):
        self.answers[1] = 'different-board'
        with self.assertRaisesRegex(RuntimeError, 'Vermeer'):
            run(['adb'], 'su')
        self.mock_run.assert_not_called()

    def test_status_on_stock(self):
        self.answers[2:] = ['user', '0', '2000', '']
        run(['adb'], 'debug-status')
        self.assertFalse(self.answers)
        self.mock_run.assert_not_called()

    def test_serial_mismatch(self):
        with self.assertRaisesRegex(RuntimeError, 'authorized device'):
            run(['adb', '-s', 'device2'], 'adb-root')
        self.assertEqual(self.mock_check_output.call_count, 1)

    @patch('android_debug.time.sleep')
    def test_disconnected_during_restart(self, sleep):
        self.mock_check_output.side_effect = self.answers + [
            'restarting', '', subprocess.CalledProcessError(1, 'adb'), '', '0']
        run(['adb.exe', '-s', 'device1'], 'adb-root')
        sleep.assert_called_once()
        for call in self.mock_check_output.call_args_list:
            self.assertEqual(call.args[0][:3], ['adb.exe', '-s', 'device1'])

    @patch('android_debug.time.sleep')
    def test_uid_did_not_change(self, sleep):
        self.answers.extend(['refused'] + ['', '2000'] * 5)
        with self.assertRaisesRegex(RuntimeError, 'did not switch'):
            run(['adb'], 'adb-root')
        self.assertFalse(self.answers)

    def test_debug_su(self):
        run(['adb'], 'su')
        self.mock_run.assert_called_once_with(['adb', '-s', 'device1', 'shell', '-t',
                                          '/system/xbin/su', '0'], check=True)

    def test_missing_su(self):
        self.answers[5] = ''
        with self.assertRaisesRegex(RuntimeError, 'No system su'):
            run(['adb'], 'su')
        self.mock_run.assert_not_called()

    def test_root(self):
        self.answers.extend(['restarting', '', '0'])
        run(['adb'], 'adb-root')
        self.assertEqual(self.mock_check_output.call_args_list[6].args[0][-1], 'root')
        self.assertFalse(self.answers)

    def test_unroot(self):
        self.answers[4] = '0'
        self.answers.extend(['restarting', '', '2000'])
        run(['adb'], 'adb-unroot')
        self.assertEqual(self.mock_check_output.call_args_list[6].args[0][-1], 'unroot')
        self.assertFalse(self.answers)
