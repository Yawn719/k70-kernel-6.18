# SPDX-License-Identifier: GPL-2.0-only
import unittest

from suspend_residency import summarize, TICKS_PER_MS


class ResidencyTests(unittest.TestCase):
    def test_per_domain_windows_and_reset(self):
        lines = [
            '[ 1] K70PM(pre_suspend): AOSD=1/10ms gpu=3/80ms adsp=1/1ms counter=19200',
            'unrelated log',
            '[ 2] K70PM(post_suspend): AOSD=2/95ms gpu=3/180ms adsp=0/0ms counter=1939200',
            'K70PM(pre_suspend): AOSD=2/95ms gpu=3/180ms counter=3840000',
            'K70PM(post_suspend): AOSD=3/145ms gpu=4/999ms counter=7680000',
        ]
        pairs, dropped, totals = summarize(lines)
        self.assertEqual((pairs, dropped), (2, 0))
        self.assertEqual(totals, {'AOSD': (2, 2, 135, 300 * TICKS_PER_MS),
                                  'gpu': (1, 0, 100, 100 * TICKS_PER_MS)})

    def test_truncation_retries_and_reversed_counter(self):
        pre = 'K70PM(pre_suspend): gpu=1/0ms counter=100'
        post = 'K70PM(post_suspend): gpu=2/1ms counter=19300'
        self.assertEqual(summarize([post, pre, pre, post, pre])[:2], (1, 3))
        self.assertFalse(summarize([pre, post[:-4]])[2])
        self.assertFalse(summarize([pre, 'K70PM(pre_suspend):', post])[2])

    def test_probe_is_not_a_suspend_attempt(self):
        probe = 'K70PM(probe): aosd=0/0ms counter=19200'
        self.assertEqual(summarize([probe]), (0, 0, {}))
