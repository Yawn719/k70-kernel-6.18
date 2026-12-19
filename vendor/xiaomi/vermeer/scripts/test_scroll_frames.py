# SPDX-License-Identifier: GPL-2.0-only
from pathlib import Path
import sqlite3
import unittest


class ScrollFramesTest(unittest.TestCase):
    def test_present_intervals(self):
        db = sqlite3.connect(':memory:')
        self.addCleanup(db.close)
        # Two display frames give a single interval for the percentile.
        class SingleInterval:
            value = None

            def step(self, gap, percentile):
                if gap is not None:
                    self.value = gap

            def finalize(self):
                return self.value

        db.create_aggregate('percentile', 2, SingleInterval)
        db.executescript('''
            CREATE TABLE actual_frame_timeline_slice(
                upid, display_frame_token, surface_frame_token, ts, dur, layer_name, present_type);
            CREATE TABLE slice(id, name, ts, dur, track_id);
            CREATE TABLE process_track(id, upid);
            INSERT INTO process_track VALUES (1, 10), (2, 20);
            INSERT INTO slice VALUES (1, 'AppScroll', 0, 50000000, 1),
                                     (2, 'AppFling', 0, 50000000, 2);
        ''')
        for token, start, presented, state in [(1, 0, 12, 'On-time Present'),
                                               (2, 3, 15, 'Dropped Frame'),
                                               (3, 8, 22, 'Late Present'),
                                               (4, 50, 65, 'On-time Present')]:
            db.execute('INSERT INTO actual_frame_timeline_slice VALUES (10, ?, ?, ?, 1000000, ?, ?)',
                       (token, token, start * 1000000, 'com.android.settings.MiuiSettings#3', state))
            db.execute('INSERT INTO actual_frame_timeline_slice VALUES (30, ?, NULL, ?, 2000000, NULL, ?)',
                       (token, (presented - 2) * 1000000, 'On-time Present'))
        query = Path(__file__).with_name('scroll_frames.sql').read_text()
        self.assertEqual(db.execute(query).fetchall(), [('AppScroll', 50, 2, 100, 10, 0)])
