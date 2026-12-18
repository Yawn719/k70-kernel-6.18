# SPDX-License-Identifier: GPL-2.0-only
"""Check the actual EROFS payload against this build's selected providers."""
import argparse
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory


def verify(out, modules):
    root = out / 'vendor-modules'
    overlay = out / 'gki-ddk-assets/vendor-overlay.erofs'
    release = (out / 'include/config/kernel.release').read_text().strip()
    if not modules or len({p.name for p in modules}) != len(modules):
        raise ValueError('Empty or duplicate release module list')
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
            group = 'ipa_modules' if module.parts[0].startswith('ipa-') else 'camera_modules'
            data = subprocess.check_output(['dump.erofs', '--cat',
                                            f'--path=/{group}/{module.name}', overlay])
            binary = Path(tmp) / module.name
            subprocess.run(['llvm-strip', '--strip-debug', '-o', binary, root / module], check=True)
            if data != binary.read_bytes():
                raise ValueError(f'Stale EROFS module {module}')
            magic = subprocess.check_output(['modinfo', '-F', 'vermagic', binary], text=True).split()
            if not magic or magic[0] != release or not {'aarch64', 'modversions'} <= set(magic):
                raise ValueError(f'{module} has unexpected vermagic {magic}')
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
