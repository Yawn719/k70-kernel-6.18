# SPDX-License-Identifier: GPL-2.0-only
"""Run the ADB report under a host shell with simulated Android commands."""
from pathlib import Path
import subprocess
import unittest


REPORT = Path(__file__).with_name('debug-report.sh').read_text()


class GuestReportTests(unittest.TestCase):
    def report(self, snapshot='', visible=False):
        shell = r'''
getprop() {
    case "$1" in
        init.svc.vendor.qvirtmgr) echo running ;;
    esac
}
pidof() { [ "$1" = qcrosvm ] && [ "$VISIBLE" = yes ]; }
cat() {
    [ "$1" = /sys/kernel/load_guestvm_cpusys_vm/boot_status ] || exit 2
    [ -n "$SNAPSHOT" ] || return 1
    printf '%s\n' "$SNAPSHOT"
}
logcat() { :; }
'''
        return subprocess.check_output(
            ['sh'], input=shell + REPORT, text=True,
            env={'PATH': '/usr/bin:/bin', 'SNAPSHOT': snapshot,
                 'VISIBLE': 'yes' if visible else 'no'})

    def test_auth_error_survives_cleanup(self):
        out = self.report('stage=auth done=1 rc=-22 vm_status=8 rpc=5600000a '
                          'rm_error=00000008 cleanup=reset cleanup_error=ffffffff '
                          'readback=match query_vm=8 extra=private')
        self.assertIn('qvirtmgr=running qcrosvm=not_visible', out)
        self.assertIn('guest_boot=auth_validation_failed', out)
        self.assertIn('cleanup_error=ffffffff', out)
        self.assertNotIn('private', out)

    def test_no_status(self):
        self.assertIn('guest_boot=unavailable', self.report())

    def test_distinguish_incomplete_and_accepted(self):
        for snapshot, expected in [
            ('stage=idle done=0 rc=-115', 'idle'),
            ('stage=auth done=0 rc=-115 rpc=5600000a rm_error=00000008', 'pending'),
            ('stage=start done=1 rc=0 vm_status=5', 'start_accepted'),
            ('stage=configure done=1 rc=-22 rpc=56000009 rm_error=00000008', 'failed'),
            ('stage=auth done=1 rc=-22 cleanup_error=00000008', 'failed'),
            ('stage=auth done=1', 'unknown'),
        ]:
            with self.subTest(snapshot=snapshot):
                out = self.report(snapshot, visible=True)
                self.assertIn('qcrosvm=visible', out)
                self.assertIn('guest_boot=' + expected + ' ', out)
