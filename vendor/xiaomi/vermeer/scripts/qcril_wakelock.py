# SPDX-License-Identifier: GPL-2.0-only
"""Correlate OS4 partial wake lock history and OEM hook transactions offline."""
import argparse
from datetime import datetime
import re

STAMP = r'(\d\d-\d\d \d\d:\d\d:\d\d\.\d{3})'
LOCK = re.compile(r'^\s*' + STAMP + r' - .* - (ACQ|REL) QcrilOemhookMsgTunnel(?: |$)')
CALL = re.compile(r'^' + STAMP + r'\s+(\d+)\s+\d+\s+\w\s+'
                  r'(?:QcrilOemhookMsgTunnel:\s+\[(\d+)\]invokeOemRilRequestRaw: serial='
                  r'|QtiOemHookAidl: oemHookRawResponse: serial no: )(\d+)\b')


def millis(stamp):
    # A single boot within a calendar year. Do not combine different clocks.
    dt = datetime.strptime('2000-' + stamp, '%Y-%m-%d %H:%M:%S.%f')
    delta = dt - datetime(2000, 1, 1)
    return delta.days * 86400000 + delta.seconds * 1000 + delta.microseconds // 1000


def intervals(power):
    # SIMs share the tag. Report the union, never assign a release to a SIM.
    depth = 0
    start = None
    for line in power:
        match = LOCK.match(line)
        if not match:
            continue
        stamp, action = match.groups()
        now = millis(stamp)
        if action == 'ACQ':
            if not depth:
                start = now
            depth += 1
        elif depth:
            depth -= 1
            if not depth and now >= start:
                yield start, now


def transactions(log):
    requests = {}
    for line in log:
        match = CALL.match(line)
        if not match:
            continue
        stamp, pid, sim, serial = match.groups()
        key = pid, serial
        now = millis(stamp)
        if sim is not None:
            requests[key] = (now, None)
        elif key in requests and now >= requests[key][0]:
            requests[key] = (requests[key][0], now)
    return list(requests.values())


def report(power, log):
    calls = transactions(log)
    power = list(power)
    for line in power:
        active = re.search(r"^\s*PARTIAL_WAKE_LOCK\s+'QcrilOemhookMsgTunnel' ACQ=-(\S+)", line)
        if active:
            yield f'active_at_snapshot={active[1]}'
    for start, end in intervals(power):
        if end - start < 10000:
            continue
        # Logging precedes acquire() by a few ms. Missing logs are not failures.
        seen = [(t, reply) for t, reply in calls if start - 20 <= t <= end]
        answered = sum(reply is not None and reply <= end for _, reply in seen)
        gap = end - max(t for t, _ in seen) if seen else 'unknown'
        yield (f'held_ms={end - start} visible_requests={len(seen)} '
               f'visible_replies_by_release={answered} last_request_to_release_ms={gap}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('power', type=argparse.FileType('r', errors='replace'))
    parser.add_argument('logcat', type=argparse.FileType('r', errors='replace'))
    args = parser.parse_args()
    with args.power, args.logcat:
        rows = list(report(args.power, args.logcat))
    print('\n'.join(rows) or 'No active or complete long hold in visible history')
