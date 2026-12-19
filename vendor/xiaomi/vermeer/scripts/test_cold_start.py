# SPDX-License-Identifier: GPL-2.0-only
from pathlib import Path
import sqlite3
import unittest


class ColdStartTest(unittest.TestCase):
    def test_main_thread_and_interval_boundaries(self):
        db = sqlite3.connect(':memory:')
        self.addCleanup(db.close)
        db.executescript("""
            CREATE TABLE android_startups(startup_id, ts, ts_end, package, startup_type);
            CREATE TABLE slice(track_id, ts, dur, name);
            CREATE TABLE thread_track(id, utid);
            CREATE TABLE thread(utid, name, is_main_thread);
            CREATE TABLE thread_state(utid, ts, dur, state, cpu);
            INSERT INTO android_startups VALUES
                (1, 10000000, 20000000, 'com.android.settings', 'cold'),
                (2, 10000000, 20000000, 'com.android.settings', 'hot');
            INSERT INTO thread VALUES (1, 'ndroid.settings', 1), (2, 'settings:remote', 1),
                                      (3, 'ndroid.settings', 0);
            INSERT INTO thread_track VALUES (11, 1), (12, 2), (13, 3);
            INSERT INTO slice VALUES (11, 12000000, 3000000, 'bindApplication'),
                                     (12, 14000000, 2000000, 'bindApplication'),
                                     (13, 13000000, 2000000, 'bindApplication');
            INSERT INTO thread_state VALUES
                (1, 9000000, 3000000, 'Running', 2), (1, 12000000, 1000000, 'R', NULL),
                (1, 13000000, 2000000, 'R+', NULL), (1, 15000000, 2000000, 'S', NULL),
                (1, 17000000, 5000000, 'Running', 3), (2, 10000000, 10000000, 'Running', 0);
        """)
        sql = Path(__file__).with_name('cold_start.sql').read_text().split(';', 1)[1]
        self.assertEqual(db.execute(sql).fetchall(), [(1, 10, 2, 3, 5, 2, 3)])
        db.execute('DELETE FROM thread_state')
        self.assertEqual(db.execute(sql).fetchall(), [(1, 10, 2, 3, None, None, None)])
        db.execute("INSERT INTO slice VALUES (11, 13000000, 1000000, 'bindApplication')")
        self.assertEqual(db.execute(sql).fetchall(), [])
