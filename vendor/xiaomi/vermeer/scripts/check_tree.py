# SPDX-License-Identifier: GPL-2.0-only
"""Check the board manifest and the common paths kept identical to ACK."""
from pathlib import Path
import subprocess
import sys

from config import read

ROOT = Path(__file__).resolve().parents[4]
BASE = '32ad3c73f56946fe24e5d5c8a52c197b171d0692'
# The published branch squashes ACK history into a single root commit.
SQUASH = '89a55ea1297392059a1e93c2c92aa19cb8edb4c2'
ACK_TREE = '903b2e4f332633f9a0c0aad400c9e34317bc3012'
SHARED = ('drivers/net/wireless', 'net/mac80211', 'net/wireless',
          'Makefile', 'BUILD.bazel', 'arch/arm64/configs/gki_defconfig', 'init/main.c',
          'init/Kconfig.gki', 'gki/aarch64/symbols', 'drivers/pci/probe.c', 'fs/namei.c',
          'fs/open.c', 'fs/exec.c', 'fs/read_write.c', 'kernel/exit.c', 'kernel/reboot.c',
          'kernel/seccomp.c', 'security/selinux/hooks.c', 'net/unix/af_unix.c',
          'fs/pstore/inode.c', 'drivers/block/brd.c', 'drivers/md/dm-ioctl.c',
          'include/trace/hooks/vendor_hooks.h')


def check_shared_paths(root):
    git = ['git', '--no-replace-objects', '-C', str(root)]
    for commit in (SQUASH, BASE):
        tree = subprocess.run([*git, 'rev-parse', '--verify', '--quiet', commit + '^{tree}'],
                              stdout=subprocess.PIPE, text=True)
        if tree.returncode:
            continue
        if tree.stdout.strip() != ACK_TREE:
            raise SystemExit(f'ACK tree mismatch for {commit}, expected {ACK_TREE}')
        if subprocess.run([*git, 'merge-base', '--is-ancestor', commit, 'HEAD']).returncode:
            continue
        diff = subprocess.run([*git, 'diff', '--exit-code', '--stat', commit, '--', *SHARED],
                              stdout=subprocess.PIPE, text=True)
        if diff.returncode == 1:
            raise SystemExit(f'Changed ACK shared paths: {diff.stdout}')
        diff.check_returncode()
        print(f'Checked ACK tree and ancestry via {commit} and {len(SHARED)} shared paths')
        return
    raise SystemExit(f'Missing ACK ancestor {BASE} or squash {SQUASH}. Check out full history.')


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
    if any(value not in rules for value in (BASE, SQUASH, ACK_TREE, 'check-vermeer')):
        raise SystemExit('Update the ACK base and validation instructions in AGENTS.md')
    for entry in ('CLAUDE.md', 'GEMINI.md', '.github/copilot-instructions.md',
                  '.cursor/rules/vermeer.mdc', '.windsurf/rules/vermeer.md',
                  'README', 'README.md', 'README.zh-CN.md', 'HISTORY.zh-CN.md',
                  'vendor/xiaomi/vermeer/README.zh-CN.md', 'tools/erofs/README.md',
                  'vendor/xiaomi/vermeer/modules/media/mmrm/test/README.txt'):
        if 'AGENTS.md' not in (ROOT / entry).read_text():
            raise SystemExit(f'{entry} does not reference AGENTS.md')
    print(f'Checked {len(values)} overrides across {len(fragments)} fragments')
    if not (ROOT / '.git').exists():
        print('Source archive, skipping Git ancestry and ACK path checks')
        return
    check_shared_paths(ROOT)


if __name__ == '__main__':
    check([Path(name).resolve() for name in sys.argv[1:]])
