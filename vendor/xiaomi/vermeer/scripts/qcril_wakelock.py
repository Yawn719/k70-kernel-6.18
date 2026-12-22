# SPDX-License-Identifier: GPL-2.0-only
"""Correlate OS4 partial wake lock history and OEM hook transactions offline."""
import argparse
from contextlib import ExitStack
from itertools import chain
from datetime import datetime
import re
import sys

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
            # Overlapping logcat snapshots can repeat a request without its reply.
            if key not in requests or requests[key][0] != now:
                requests[key] = (now, None)
        elif key in requests and now >= requests[key][0]:
            start, previous = requests[key]
            requests[key] = (start, min(previous, now) if previous is not None else now)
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
        first = max(0, min(t for t, _ in seen) - start) if seen else 'unknown'
        gap = end - max(t for t, _ in seen) if seen else 'unknown'
        yield (f'held_ms={end - start} visible_requests={len(seen)} '
               f'visible_replies_by_release={answered} first_visible_delay_ms={first} '
               f'last_request_to_release_ms={gap}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('power')
    parser.add_argument('logcat', nargs='+', help='threadtime snapshots, oldest first')
    args = parser.parse_args()
    with ExitStack() as stack:
        def read(path):
            return sys.stdin if path == '-' else stack.enter_context(open(path, errors='replace'))

        power = read(args.power)
        rows = list(report(power, chain.from_iterable(read(p) for p in args.logcat)))
    print('\n'.join(rows) or 'No active or complete long hold in visible history')
