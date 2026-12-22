# SPDX-License-Identifier: GPL-2.0-only
"""Check the actual EROFS payload against this build's selected providers."""
import argparse
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

import wlan


def verify(out, modules):
    root = out / 'vendor-modules'
    overlay = out / 'gki-ddk-assets/vendor-overlay.erofs'
    release = (out / 'include/config/kernel.release').read_text().strip()
    if not modules or len({p.name for p in modules}) != len(modules):
        raise ValueError('Empty or duplicate release module list')
    names = tuple(m.stem for m in modules if wlan.group(m) == 'wlan_modules')
    if names != wlan.NAMES:
        raise ValueError('Unexpected Kiwi module list or dependency order')

    def read(path):
        return subprocess.check_output(['dump.erofs', '--cat', '--path=/' + path, overlay], text=True)

    base = Path(__file__).resolve().parents[4] / 'vermeer-assets/vendor-overlay.erofs'
    original = subprocess.check_output(['dump.erofs', '--cat', '--path=/vendor_modprobe.sh', base],
                                       text=True)
    loader, service = wlan.configure_loader(original, '', os.environ.get('WLAN_LOAD', 'ready'))
    rc = read('init.qcom.rc')
    if (read('vendor_modprobe.sh') != loader or not rc.endswith(service) or
            rc.count('vendor.vermeer-wlan') != service.count('vendor.vermeer-wlan')):
        raise ValueError('Unexpected WLAN startup path')
    loaded = set()
    exports = {}
    files = [out / 'vmlinux.symvers'] + [root / name / 'Module.symvers'
                                        for name in sorted({p.parts[0] for p in modules})]
    for file in files:
        for line in file.read_text().splitlines():
            crc, symbol, owner, *_ = line.split()
            if owner != 'vmlinux':
                provider = file.parent.relative_to(root) / (owner + '.ko')
                if provider not in modules:
                    continue
            if symbol in exports:
                raise ValueError(f'Duplicate provider for {symbol}')
            exports[symbol] = int(crc, 16)
    count = 0
    with TemporaryDirectory() as tmp:
        for module in modules:
            group = wlan.group(module)
            data = subprocess.check_output(['dump.erofs', '--cat',
                                            f'--path=/{group}/{module.name}', overlay])
            binary = Path(tmp) / module.name
            subprocess.run(['llvm-strip', '--strip-debug', '-o', binary, root / module], check=True)
            if data != binary.read_bytes():
                raise ValueError(f'Stale EROFS module {module}')
            magic = subprocess.check_output(['modinfo', '-F', 'vermagic', binary], text=True).split()
            if not magic or magic[0] != release or not {'aarch64', 'modversions'} <= set(magic):
                raise ValueError(f'{module} has unexpected vermagic {magic}')
            if group == 'wlan_modules':
                def info(field):
                    return subprocess.check_output(['modinfo', '-F', field, binary], text=True).strip()
                if info('name') != module.stem or set(filter(None, info('depends').split(','))) - loaded:
                    raise ValueError(f'Unexpected WLAN identity or unloaded dependency for {module}')
                loaded.add(module.stem)
            versions = subprocess.check_output(['modprobe', '--show-modversions', binary], text=True)
            if not versions.strip():
                raise ValueError(f'{module} has no recorded CRCs')
            for line in versions.splitlines():
                crc, symbol = line.split()
                if exports.get(symbol) != int(crc, 16):
                    raise ValueError(f'{module} has missing or mismatched import {symbol}')
                count += 1
    print(f'Verified {len(modules)} EROFS modules and {count} symbol CRCs for {release}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('out', type=Path)
    parser.add_argument('modules', type=Path, nargs='+')
    args = parser.parse_args()
    verify(args.out, args.modules)
