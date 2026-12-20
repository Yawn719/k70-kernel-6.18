#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check OS4 Vermeer virtual board temperature inputs without changing the device."""
import argparse
import subprocess
import sys

# OS4.0.2.0 Vermeer DTBO 54 and mi_thermald VIRTUAL-SENSOR0.
INPUTS = {
    'battery': None, 'pa_therm0': 0x147, 'pa_therm1': 0x148, 'quiet_therm': 0x144,
    'charger_therm0': 0x149, 'wifi_therm': 0x74d, 'cpu_therm': 0x146,
}

PROBE = r'''
[ "$(getprop ro.product.device)" = vermeer ] || exit 2
[ "$(getprop ro.build.version.incremental)" = OS4.0.2.0.XNKCNXM ] || exit 2
base=/sys/class/thermal
for zone in "$base"/thermal_zone*; do
    name=$(cat "$zone/type" 2>/dev/null) || continue
    case "$name" in
        battery|pa_therm0|pa_therm1|quiet_therm|charger_therm0|wifi_therm|cpu_therm)
            printf '%s=%s\n' "$name" "$(cat "$zone/temp" 2>/dev/null)" ;;
    esac
done
for name in board_sensor board_sensor_temp; do
    printf '%s=%s\n' "$name" "$(cat "$base/thermal_message/$name" 2>/dev/null)"
done
printf 'daemon=%s\n' "$(getprop init.svc.mi_thermald)"
'''


def diagnose(output):
    values = dict(line.split('=', 1) for line in output.splitlines() if '=' in line)
    issues = []
    if values.get('daemon') != 'running':
        issues.append('mi_thermald is not running')
    if values.get('board_sensor') != 'VIRTUAL-SENSOR0':
        issues.append('unexpected or unreadable board_sensor')
    for name, channel in INPUTS.items():
        if name not in values:
            suffix = f' (ADC5 Gen3 {channel:#x})' if channel is not None else ''
            issues.append(f'missing zone {name}{suffix}')
        elif not valid_reading(values[name]):
            issues.append(f'invalid input {name}')
    if not valid_reading(values.get('board_sensor_temp', '')):
        issues.append('board_sensor_temp is empty, unreadable or out of range')
    return issues


def valid_reading(value):
    try:
        return -40000 <= int(value) <= 125000
    except ValueError:
        return False


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--adb', default='adb')
    parser.add_argument('-t', '--transport-id', type=int)
    args = parser.parse_args()
    command = [args.adb]
    if args.transport_id is not None:
        command.extend(['-t', str(args.transport_id)])
    result = subprocess.run(command + ['shell', 'sh'], input=PROBE, text=True,
                            stdout=subprocess.PIPE, timeout=15)
    if result.returncode:
        sys.exit('ADB probe failed or the device is not Vermeer OS4.0.2.0.XNKCNXM')
    issues = diagnose(result.stdout)
    if issues:
        sys.exit('\n'.join(issues))
    print('All seven inputs and VIRTUAL-SENSOR0 have readings')


if __name__ == '__main__':
    main()
