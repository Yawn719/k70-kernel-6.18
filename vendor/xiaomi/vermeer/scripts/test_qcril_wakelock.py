# SPDX-License-Identifier: GPL-2.0-only
import unittest

from qcril_wakelock import intervals, report


def event(time, action):
    return f'  01-01 00:{time} - 123 (service) - {action} QcrilOemhookMsgTunnel (partial)'


class TunnelTests(unittest.TestCase):
    def test_timeout_and_pid_scope(self):
        power = [event('01:03.080', 'ACQ'), event('02:39.152', 'REL')]
        log = [
            '01-01 00:01:03.078  4  5 I QcrilOemhookMsgTunnel: [0]invokeOemRilRequestRaw: serial=1 length=8',
            '01-01 00:01:03.079  9  6 I QtiOemHookAidl: oemHookRawResponse: serial no: 1 error: 0',
            '01-01 00:01:39.145  4  5 I QcrilOemhookMsgTunnel: [0]invokeOemRilRequestRaw: serial=2 length=8',
            '01-01 00:01:39.149  4  6 I QtiOemHookAidl: oemHookRawResponse: serial no: 2 error: 0',
            '01-01 00:02:39.153  4  6 I QtiOemHookAidl: oemHookRawResponse: serial no: 1 error: 0',
        ]
        self.assertEqual(list(report(power, log)), [
            'held_ms=96072 visible_requests=2 visible_replies_by_release=1 first_visible_delay_ms=0 last_request_to_release_ms=60007'])

    def test_overlap_and_missing_events(self):
        power = [event('00:01.000', 'REL'), event('00:02.000', 'ACQ'),
                 event('00:03.000', 'ACQ'), event('00:04.000', 'REL'),
                 event('00:14.000', 'REL'), event('00:15.000', 'ACQ')]
        self.assertEqual(list(intervals(power)), [(2000, 14000)])
        self.assertIn('last_request_to_release_ms=unknown', next(report(power, [])))

    def test_short_and_reversed(self):
        self.assertEqual(list(report([event('00:02.000', 'ACQ'), event('00:02.050', 'REL'),
                                     event('00:03.000', 'ACQ'), event('00:01.000', 'REL')], [])), [])

    def test_active_is_not_a_completed_interval(self):
        power = ["  PARTIAL_WAKE_LOCK   'QcrilOemhookMsgTunnel' ACQ=-1m2s30ms LONG (uid=123)",
                 event('00:01.000', 'ACQ')]
        self.assertEqual(list(report(power, [])), ['active_at_snapshot=1m2s30ms'])

    def test_rolled_and_repeated_messages(self):
        power = [event('00:01.000', 'ACQ'), event('01:10.000', 'REL')]
        call = '01-01 00:00:10.000  4  5 I QcrilOemhookMsgTunnel: [0]invokeOemRilRequestRaw: serial=1'
        reply = '01-01 00:00:10.005  4  6 I QtiOemHookAidl: oemHookRawResponse: serial no: 1 error: 0'
        row = next(report(power, [call, reply, call]))
        self.assertIn('visible_requests=1 visible_replies_by_release=1', row)
        self.assertIn('first_visible_delay_ms=9000 last_request_to_release_ms=60000', row)
