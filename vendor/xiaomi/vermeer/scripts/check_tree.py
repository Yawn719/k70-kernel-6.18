# SPDX-License-Identifier: GPL-2.0-only
"""Check the board manifest and the common paths kept identical to ACK."""
from pathlib import Path
import subprocess
import sys

from config import read

ROOT = Path(__file__).resolve().parents[4]
BASE = '32ad3c73f56946fe24e5d5c8a52c197b171d0692'
SHARED = ('Makefile', 'BUILD.bazel', 'arch/arm64/configs/gki_defconfig', 'init/main.c',
          'init/Kconfig.gki', 'gki/aarch64/symbols', 'drivers/pci/probe.c', 'fs/namei.c',
          'fs/open.c', 'fs/exec.c', 'fs/read_write.c', 'kernel/exit.c', 'kernel/reboot.c',
          'kernel/seccomp.c', 'security/selinux/hooks.c', 'net/unix/af_unix.c',
          'fs/pstore/inode.c', 'drivers/block/brd.c', 'drivers/md/dm-ioctl.c',
          'include/trace/hooks/vendor_hooks.h')


def check(fragments):
    folder = ROOT / 'arch/arm64/configs/vermeer'
    if len(set(fragments)) != len(fragments) or set(fragments) != set(folder.glob('*.config')):
        raise SystemExit('Update the explicit fragment list in build/config.mk')
    values = read(fragments)
    if values.get('CONFIG_XIAOMI_VERMEER') != 'y':
        raise SystemExit('Missing Vermeer platform selection')
    for suffix in ('DEBUG', 'BOOT_LOG', 'VENDOR_BOOT'):
        if 'CONFIG_XIAOMI_VERMEER_' + suffix in values:
            raise SystemExit(f'{suffix} is selected by the build mode')
    rules = (ROOT / 'AGENTS.md').read_text()
    if BASE not in rules or 'check-vermeer' not in rules:
        raise SystemExit('Update the ACK base and validation instructions in AGENTS.md')
    for entry in ('CLAUDE.md', 'GEMINI.md', '.github/copilot-instructions.md',
                  '.cursor/rules/vermeer.mdc', '.windsurf/rules/vermeer.md',
                  'README', 'README.md', 'README.zh-CN.md',
                  'vendor/xiaomi/vermeer/README.zh-CN.md', 'tools/erofs/README.md',
                  'vendor/xiaomi/vermeer/modules/media/mmrm/test/README.txt'):
        if 'AGENTS.md' not in (ROOT / entry).read_text():
            raise SystemExit(f'{entry} does not reference AGENTS.md')
    print(f'Checked {len(values)} overrides across {len(fragments)} fragments')
    if not (ROOT / '.git').exists():
        print('Source archive, skipping Git ancestry and ACK path checks')
        return
    git = ['git', '-C', str(ROOT)]
    if subprocess.run([*git, 'merge-base', '--is-ancestor', BASE, 'HEAD']).returncode:
        raise SystemExit(f'ACK base missing from history, check shallow checkout and fetch {BASE}')
    subprocess.run([*git, 'diff', '--exit-code', '--stat', BASE, '--', *SHARED], check=True)
    print(f'Checked ACK ancestry and {len(SHARED)} shared paths')


if __name__ == '__main__':
    check([Path(name).resolve() for name in sys.argv[1:]])
