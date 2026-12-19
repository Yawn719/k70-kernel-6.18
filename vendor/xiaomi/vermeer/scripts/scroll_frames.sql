-- SPDX-License-Identifier: GPL-2.0-only
-- Settings on OS4. Match application frames to FrameTimeline display slices. The end
-- of an app slice only signals that the buffer is ready for composition.
WITH frames AS (
    SELECT app.upid, display.display_frame_token, MAX(app.ts) AS started,
           display.ts + display.dur AS presented
    FROM actual_frame_timeline_slice AS app
    JOIN actual_frame_timeline_slice AS display USING (display_frame_token)
    WHERE app.layer_name GLOB '*com.android.settings.MiuiSettings#*'
      AND display.surface_frame_token IS NULL AND display.layer_name IS NULL
      AND app.dur > 0 AND display.dur > 0
      AND app.present_type != 'Dropped Frame' AND display.present_type != 'Dropped Frame'
    GROUP BY app.upid, display.display_frame_token, presented
), gestures AS (
    SELECT s.id, s.name, s.ts, s.dur, tr.upid
    FROM slice AS s JOIN process_track AS tr ON tr.id = s.track_id
    WHERE s.name IN ('AppScroll', 'AppFling') AND s.dur > 0
), events AS (
    SELECT t.upid, s.name, s.ts, s.dur
    FROM slice AS s JOIN thread_track AS tr ON tr.id = s.track_id
    JOIN thread AS t USING (utid)
    WHERE (t.is_main_thread AND (s.name GLOB 'Choreographer#doFrame [0-9]*'
           OR s.name GLOB 'deliverInputEvent src=0x1002 *'
           OR s.name IN ('traversal', 'postAndWait')))
       OR (t.name = 'RenderThread' AND s.name = 'waitForBufferRelease')
), activity AS (
    -- Aggregate separately so multiple input events cannot multiply frames.
    SELECT g.id, SUM(e.name GLOB 'Choreographer#doFrame *') AS callbacks,
           SUM(e.name GLOB 'deliverInputEvent *') AS touch_events,
           SUM(e.name = 'traversal') AS traversals,
           ROUND(AVG(CASE WHEN e.name = 'postAndWait' AND e.dur > 0
                          THEN e.dur END) / 1e6, 2) AS ui_wait_ms,
           ROUND(AVG(CASE WHEN e.name = 'waitForBufferRelease' AND e.dur > 0
                          THEN e.dur END) / 1e6, 2) AS buffer_wait_ms
    FROM gestures AS g JOIN events AS e USING (upid)
    WHERE e.ts >= g.ts AND e.ts < g.ts + g.dur
    GROUP BY g.id
), intervals AS (
    SELECT g.id, g.name, g.ts, g.dur, f.presented,
           f.presented - LAG(f.presented) OVER (PARTITION BY g.id ORDER BY f.presented) AS gap
    FROM gestures AS g JOIN frames AS f USING (upid)
    WHERE f.started >= g.ts AND f.started < g.ts + g.dur
)
SELECT name, ROUND(dur / 1e6) AS gesture_ms, COUNT(*) AS frames,
       ROUND(1e9 / AVG(gap), 1) AS fps,
       ROUND(PERCENTILE(gap, 95) / 1e6, 2) AS p95_ms,
       SUM(gap > 20000000) AS over_20ms,
       callbacks, touch_events, traversals, ui_wait_ms, buffer_wait_ms
FROM intervals LEFT JOIN activity USING (id)
GROUP BY id HAVING COUNT(*) >= 2 ORDER BY ts;
