# SPDX-License-Identifier: GPL-2.0-only
"""Use the debug services provided by a paired Vermeer userdebug/eng build."""
import argparse
import shlex
import subprocess
import time


def run(adb, action):
    if not adb or (len(adb) != 1 and (len(adb) != 3 or adb[1] != '-s')):
        raise RuntimeError('Set ADB to the executable, optionally followed by -s SERIAL')

    def query(*args):
        return subprocess.check_output([*adb, *args], text=True, timeout=10).strip()

    serial = query('get-serialno')
    if not serial or serial == 'unknown' or (len(adb) == 3 and serial != adb[2]):
        raise RuntimeError('Select one authorized device with adb -s')
    # Pin subsequent operations across the adbd restart.
    adb = [adb[0], '-s', serial]
    if query('shell', 'getprop', 'ro.product.device') != 'vermeer':
        raise RuntimeError('Expected a Vermeer device')
    variant = query('shell', 'getprop', 'ro.build.type')
    debug = query('shell', 'getprop', 'ro.debuggable')
    uid = query('shell', 'id', '-u')
    has_su = query('shell', 'command -v su || true')
    print(f'build={variant} debuggable={debug} adb_uid={uid} su={has_su or "absent"}', flush=True)
    if action == 'debug-status':
        return
    if variant not in ('eng', 'userdebug') or debug != '1':
        raise RuntimeError('Requires an Android userdebug or eng system with ro.debuggable=1')
    if action == 'su':
        if has_su not in ('/system/xbin/su', '/system/bin/su'):
            raise RuntimeError('No system su on this debug build')
        subprocess.run([*adb, 'shell', '-t', has_su, '0'], check=True)
        return
    target = '0' if action == 'adb-root' else '2000'
    if uid == target:
        return
    print(query('root' if action == 'adb-root' else 'unroot'))
    for _ in range(5):
        # The old transport may disappear between wait-for-device and id.
        try:
            query('wait-for-device')
            observed = query('shell', 'id', '-u')
        except subprocess.CalledProcessError:
            observed = None
        if observed == target:
            print(f'adb_uid={target}')
            return
        time.sleep(0.5)
    raise RuntimeError('adbd did not switch to the requested UID')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=['debug-status', 'su', 'adb-root', 'adb-unroot'])
    parser.add_argument('--adb', default='adb')
    args = parser.parse_args()
    try:
        run(shlex.split(args.adb), args.action)
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f'{error}\n')
