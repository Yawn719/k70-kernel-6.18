-- SPDX-License-Identifier: GPL-2.0-only
-- OS4 can still label the new process zygote64. Identify the Settings main
-- thread by its bindApplication event, excluding remote and stale processes.
INCLUDE PERFETTO MODULE android.startup.startups;

WITH launches AS (
    SELECT a.startup_id, a.ts, a.ts_end, t.utid, s.ts AS binding, s.dur AS bind_dur
    FROM android_startups AS a
    JOIN slice AS s ON s.ts >= a.ts AND s.ts < a.ts_end
    JOIN thread_track AS tr ON tr.id = s.track_id
    JOIN thread AS t USING (utid)
    WHERE a.package = 'com.android.settings' AND a.startup_type = 'cold'
      AND t.is_main_thread AND t.name = 'ndroid.settings'
      AND s.name = 'bindApplication' AND s.dur > 0
    GROUP BY a.startup_id HAVING COUNT(*) = 1
), states AS (
    SELECT a.startup_id, st.state, st.cpu,
           MIN(st.ts + st.dur, a.ts_end) - MAX(st.ts, a.ts) AS overlap_ns
    FROM launches AS a JOIN thread_state AS st USING (utid)
    WHERE st.ts < a.ts_end AND st.ts + st.dur > a.ts AND st.dur > 0
), timing AS (
    SELECT startup_id,
           SUM(CASE WHEN state = 'Running' THEN overlap_ns ELSE 0 END) AS running,
           SUM(CASE WHEN state = 'Running' AND cpu BETWEEN 0 AND 2
                    THEN overlap_ns ELSE 0 END) AS little,
           SUM(CASE WHEN state IN ('R', 'R+') THEN overlap_ns ELSE 0 END) AS runnable
    FROM states GROUP BY startup_id
)
SELECT a.startup_id, ROUND((ts_end - ts) / 1e6, 1) AS total_ms,
       ROUND((binding - ts) / 1e6, 1) AS before_bind_ms,
       ROUND(bind_dur / 1e6, 1) AS bind_ms,
       ROUND(running / 1e6, 1) AS main_cpu_ms,
       ROUND(little / 1e6, 1) AS little_cpu_ms,
       ROUND(runnable / 1e6, 1) AS ready_ms
FROM launches AS a LEFT JOIN timing USING (startup_id)
ORDER BY ts;
