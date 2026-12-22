# SPDX-License-Identifier: GPL-2.0-only
"""Summarize Vermeer K70PM snapshots from a single boot, without polling."""
from collections import Counter
import re
import sys

# Same always-on timer and conversion as k70_log_qcom_stats().
TICKS_PER_MS = 19200
MARKER = re.compile(r'K70PM\((pre|post)_suspend\):\s*(.*?)\s*counter=(\d+)\s*$')
DOMAIN = re.compile(r'([a-zA-Z0-9_]+)=(\d+)/(\d+)ms')
LPM = re.compile(r'\b(lpm[0-9a-f]{2})=(\d+)/(\d+)ticks\b')


def summarize(lines, modes=None):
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
        lpm = {}
        for mode, count, ticks in LPM.findall(fields):
            # Duplicate firmware mode IDs cannot be paired reliably.
            lpm[mode] = None if mode in lpm else (int(count), int(ticks))
        if phase == 'pre':
            if pending is not None:
                dropped += 1
            pending = now, snapshot, lpm
            continue
        if pending is None:
            dropped += 1
            continue
        start, before, previous = pending
        pending = None
        if now <= start:
            dropped += 1
            continue
        elapsed = now - start
        pairs += 1
        if modes is not None:
            for mode in previous.keys() & lpm.keys():
                if previous[mode] is None or lpm[mode] is None:
                    continue
                count, ticks = (b - a for a, b in zip(previous[mode], lpm[mode]))
                if count >= 0 and ticks >= 0:
                    modes[mode + '_windows'] += 1
                    modes[mode + '_entries'] += count
                    modes[mode + '_ticks'] += ticks
        for name in before.keys() & snapshot.keys():
            entries, ms = (end - begin for begin, end in zip(before[name], snapshot[name]))
            # Ignore resets and torn samples. The firmware totals are rounded
            # down to milliseconds separately at each end of the window.
            if entries < 0 or ms < 0 or ms * TICKS_PER_MS > elapsed + TICKS_PER_MS:
                if modes is not None:
                    modes[f'invalid {name}'] += 1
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
                for name, value in re.findall(
                        r'\bb:(MC0|SH0|SN0|CN0)=(0x[0-9a-fA-F]{1,8})(?=\s|$)', line):
                    cmd = int(value, 16)
                    if cmd & (1 << 29) and cmd & 0x0fffffff:
                        stats[name + '_nonzero'] += 1
                        x, y = (cmd >> 14) & 0x3fff, cmd & 0x3fff
                        stats[f'vote {name} X={x} Y={y}'] += 1
            elif 'K70USB: unplug ' in line:
                result = re.search(r'K70USB: unplug role=\d+ hs_valid=[01] ss_present=[01] l2=[01]\b', line)
                if result:
                    stats[result[0]] += 1
            elif 'HS-PHY not in L2' in line:
                stats['usb_l2_warnings'] += 1
            elif 'K70XO:' in line:
                ref = re.search(r'K70XO: (\S+) direct=(\d+) boot_hold=(\d+)', line)
                if ref:
                    stats[ref[0]] += 1
            yield line

    return summarize(samples(), stats), stats


def main():
    (pairs, dropped, totals), stats = analyze(sys.stdin)
    print(f"rx_aborts={stats['rx_aborts']} alarm_busy={stats['alarm_busy']} "
          f"rpmh_samples={stats['rpmh_samples']} MC0_nonzero={stats['MC0_nonzero']} "
          f"SH0_nonzero={stats['SH0_nonzero']}")
    for key in sorted(stats):
        if key.startswith(('vote ', 'K70XO:', 'K70USB:', 'invalid ', 'usb_l2_warnings')):
            print(f'{key} samples={stats[key]}')
    for mode in sorted(k.removesuffix('_windows') for k in stats if k.startswith('lpm') and k.endswith('_windows')):
        print(f"{mode} windows={stats[mode + '_windows']} entries={stats[mode + '_entries']} "
              f"ticks={stats[mode + '_ticks']}")
    print(f'windows={pairs} unpaired_or_invalid={dropped}')
    if not totals:
        sys.exit('No usable K70PM domain pairs')
    print('domain windows entries sleep_ms window_ms residency')
    for name, (n, count, sleep, ticks) in sorted(totals.items()):
        elapsed = ticks / TICKS_PER_MS
        print(name, n, count, sleep, f'{elapsed:.1f}', f'{min(100, 100 * sleep / elapsed):.2f}%')


if __name__ == '__main__':
    main()
