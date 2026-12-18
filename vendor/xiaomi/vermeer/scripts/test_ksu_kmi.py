# SPDX-License-Identifier: GPL-2.0-only
from pathlib import Path
import subprocess
import tempfile
import unittest

from prepare_init_boot import kmi, same_ksu_kmi


class KernelSuKmiTest(unittest.TestCase):
    def test_host_and_recovery(self):
        script = Path(__file__).resolve().parents[1] / 'anykernel/tools/ksu-kmi.sh'
        release = '6.18.68-android17-6-4k-vermeer-v1'
        with tempfile.TemporaryDirectory() as tmp:
            d = Path(tmp)
            (d / 'target.kmi').write_text(kmi(release))
            (d / 'known-ksu.sha256').write_text('unknown')
            for version, expected in [('6.18.65-android17-6-4k', 0), ('6.18.100-android17-6', 0),
                                      ('6.18.65-android17-60', 1), ('6.18.65-android16-6', 1),
                                      ('5.15.202-android13-5.15', 1), ('6.18.65-4k', 2)]:
                with self.subTest(version=version):
                    body = b'\0vermagic=' + version.encode() + b' SMP aarch64\0'
                    (d / 'current.ko').write_bytes(body)
                    if expected == 2:
                        with self.assertRaises(ValueError):
                            same_ksu_kmi(body, release)
                    else:
                        self.assertEqual(same_ksu_kmi(body, release), expected == 0)
                    result = subprocess.run(['sh', '-c', '. "$1"; match_ksu current.ko', 'test', script], cwd=d)
                    self.assertEqual(result.returncode, expected)
