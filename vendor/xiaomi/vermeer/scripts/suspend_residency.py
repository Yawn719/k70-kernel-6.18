# SPDX-License-Identifier: GPL-2.0-only
"""Summarize Vermeer K70PM snapshots from a single boot, without polling."""
from collections import Counter
import re
import sys

# Same always-on timer and conversion as k70_log_qcom_stats().
TICKS_PER_MS = 19200
MARKER = re.compile(r'K70PM\((pre|post)_suspend\):\s*(.*?)\s*counter=(\d+)\s*$')
DOMAIN = re.compile(r'([a-zA-Z0-9_]+)=(\d+)/(\d+)ms')


def summarize(lines):
    pending = None
    totals = {}
    pairs = dropped = 0
    for line in lines:
        if 'K70PM(' not in line or 'K70PM(probe):' in line:
            continue
        match = MARKER.search(line)
        if not match:
            pending = None
            dropped += 1
            continue
        phase, fields, counter = match.groups()
        now = int(counter)
        snapshot = {name: (int(count), int(ms))
                    for name, count, ms in DOMAIN.findall(fields)}
        if phase == 'pre':
            if pending is not None:
                dropped += 1
            pending = now, snapshot
            continue
        if pending is None:
            dropped += 1
            continue
        start, before = pending
        pending = None
        if now <= start:
            dropped += 1
            continue
        elapsed = now - start
        pairs += 1
        for name in before.keys() & snapshot.keys():
            entries, ms = (end - begin for begin, end in zip(before[name], snapshot[name]))
            # Ignore resets and torn samples. The firmware totals are rounded
            # down to milliseconds separately at each end of the window.
            if entries < 0 or ms < 0 or ms * TICKS_PER_MS > elapsed + TICKS_PER_MS:
                continue
            n, count, sleep, ticks = totals.get(name, (0, 0, 0, 0))
            totals[name] = n + 1, count + entries, sleep + ms, ticks + elapsed
    return pairs, dropped + int(pending is not None), totals


def analyze(lines):
    """Count actual kernel abort reports separately from IRQ and PM hints."""
    stats = Counter()

    def samples():
        for line in lines:
            if 'Abort: Pending Wakeup Sources:' in line:
                if 'qcom_rx_wakelock' in line.split('Abort:', 1)[1].split():
                    stats['rx_aborts'] += 1
            elif 'Abort: Device alarmtimer.0.auto failed to suspend: error -16' in line:
                stats['alarm_busy'] += 1
            elif 'K70RPMH(in_susp#' in line:
                stats['rpmh_samples'] += 1
                # Valid bit and 14-bit X/Y votes from include/soc/qcom/tcs.h.
                for name, value in re.findall(r'b:(MC0|SH0)=(0x[0-9a-fA-F]+)', line):
                    cmd = int(value, 16)
                    if cmd & (1 << 29) and cmd & 0x0fffffff:
                        stats[name + '_nonzero'] += 1
            yield line

    return summarize(samples()), stats


def main():
    (pairs, dropped, totals), stats = analyze(sys.stdin)
    print(f"rx_aborts={stats['rx_aborts']} alarm_busy={stats['alarm_busy']} "
          f"rpmh_samples={stats['rpmh_samples']} MC0_nonzero={stats['MC0_nonzero']} "
          f"SH0_nonzero={stats['SH0_nonzero']}")
    print(f'windows={pairs} unpaired_or_invalid={dropped}')
    if not totals:
        sys.exit('No usable K70PM domain pairs')
    print('domain windows entries sleep_ms window_ms residency')
    for name, (n, count, sleep, ticks) in sorted(totals.items()):
        elapsed = ticks / TICKS_PER_MS
        print(name, n, count, sleep, f'{elapsed:.1f}', f'{min(100, 100 * sleep / elapsed):.2f}%')


if __name__ == '__main__':
    main()
