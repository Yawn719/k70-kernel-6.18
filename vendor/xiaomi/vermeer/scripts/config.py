# SPDX-License-Identifier: GPL-2.0-only
"""Apply board overrides once, then check the values resolved by Kconfig."""
import argparse
from pathlib import Path
import re


def settings(path):
    for number, line in enumerate(path.read_text().splitlines(), 1):
        match = re.fullmatch(r'(CONFIG_\w+)=(.+)|# (CONFIG_\w+) is not set', line)
        if match:
            yield match[1] or match[3], match[2] or 'n', number
        elif line.strip() and (not line.startswith('#') or line.startswith('# CONFIG_')):
            raise ValueError(f'{path}:{number}: invalid setting {line!r}')


def read(paths):
    result = {}
    owners = {}
    for path in paths:
        for key, value, line in settings(path):
            if key in owners:
                raise ValueError(f'{path}:{line}: {key} already in {owners[key]}')
            owners[key] = f'{path}:{line}'
            result[key] = value
    return result


def merge(output, base, fragments):
    values = read([base])
    values.update(read(fragments))
    output.write_text(''.join(f'# {k} is not set\n' if v == 'n' else f'{k}={v}\n'
                              for k, v in values.items()))


def verify(output, requested, fragments):
    actual = read([output])
    wanted = read([requested])
    # Include mode switches applied by scripts/config after merging the files.
    keys = set(read(fragments)) | {f'CONFIG_XIAOMI_VERMEER_{key}' for key in
                                   ('VENDOR_BOOT', 'BOOT_LOG', 'DEBUG')}
    errors = []
    for key in sorted(keys):
        if wanted.get(key, 'n') != actual.get(key, 'n'):
            errors.append(f"{key}: requested {wanted.get(key, 'n')}, got {actual.get(key, 'n')}")
    if errors:
        raise ValueError('Vermeer config mismatch\n' + '\n'.join(errors))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=['merge', 'verify'])
    parser.add_argument('output', type=Path)
    parser.add_argument('input', type=Path)
    parser.add_argument('fragments', nargs='+', type=Path)
    args = parser.parse_args()
    try:
        (merge if args.action == 'merge' else verify)(args.output, args.input, args.fragments)
    except (ValueError, OSError) as error:
        parser.error(str(error))
