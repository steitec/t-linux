#!/usr/bin/env python3
"""Host tests for usr/sbin/etc-update, which brings /etc up to date after an update.

BOARD_SH picks the shell, as in test-keepconfig.py.
"""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
SH = os.environ.get('BOARD_SH', 'sh')
SCRIPT = ROOT / 'new-files/board/espressif/esp32s3/rootfs_overlay/usr/sbin/etc-update'

V1 = {'init.d/S10a': 'a1', 'init.d/S20gone': 'g1', 'TZ': 'CET', 'profile': 'p1', 'hosts': 'h'}
V2 = {'init.d/S10a': 'a2', 'init.d/S30new': 'n2', 'TZ': 'CET', 'profile': 'p2', 'hosts': 'h',
      'extra.d/x': 'x2'}


def sums(files):
    return ''.join('%s  %s\n' % (hashlib.sha256(t.encode()).hexdigest(), n)
                   for n, t in sorted(files.items()))


class EtcUpdateTests(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix='etc-update-'))
        self.addCleanup(shutil.rmtree, self.dir, ignore_errors=True)
        self.etc, self.factory, self.share = (self.dir / n for n in ('etc', 'factory', 'share'))
        self.share.mkdir()
        self.fill(self.etc, V1)
        (self.etc / '.t-linux.sums').write_text(sums(V1))
        self.image(V2)

    def fill(self, where, files):
        for name, text in files.items():
            path = where / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)
            path.chmod(0o755 if 'init.d' in name else 0o644)

    def image(self, files):
        shutil.rmtree(self.factory, ignore_errors=True)
        self.fill(self.factory, files)
        (self.share / 'etc.sums').write_text(sums(files))

    def run_script(self, code=0):
        env = {**os.environ, 'ETC': str(self.etc), 'SHARE': str(self.share),
               'FACTORY': str(self.factory), 'NOW': str(self.dir / 'now'), 'DO': str(self.dir / 'do')}
        result = subprocess.run([SH, str(SCRIPT)], capture_output=True, text=True, env=env, timeout=30)
        self.assertEqual(result.returncode, code, result.stderr)
        return result.stdout

    def read(self, name):
        return (self.etc / name).read_text()

    def test_update(self):
        out = self.run_script()
        self.assertEqual(self.read('init.d/S10a'), 'a2')
        self.assertEqual((self.etc / 'init.d/S10a').stat().st_mode & 0o777, 0o755)
        self.assertEqual(self.read('init.d/S30new'), 'n2')
        self.assertEqual(self.read('extra.d/x'), 'x2')
        self.assertFalse((self.etc / 'init.d/S20gone').exists())
        self.assertEqual(self.read('.t-linux.sums'), sums(V2))
        self.assertNotIn('TZ', out)
        self.assertEqual(sorted(p.name for p in self.etc.rglob('*.new')), [])

    def test_second_start_does_nothing(self):
        self.run_script()
        before = {p: p.stat().st_mtime_ns for p in self.etc.rglob('*')}
        self.assertEqual(self.run_script(), '')
        self.assertEqual(before, {p: p.stat().st_mtime_ns for p in self.etc.rglob('*')})

    def test_changes_of_the_user_stay(self):
        self.fill(self.etc, {'init.d/S10a': 'mine', 'init.d/S20gone': 'mine too', 'TZ': 'UTC',
                             'wpa_supplicant.conf': 'secret'})
        out = self.run_script()
        self.assertEqual(self.read('init.d/S10a'), 'mine')
        self.assertEqual(self.read('init.d/S20gone'), 'mine too')
        self.assertEqual(self.read('TZ'), 'UTC')
        self.assertEqual(self.read('wpa_supplicant.conf'), 'secret')
        self.assertIn('S10a was changed by you', out)
        self.assertNotIn('TZ', out)     # T-Linux did not change it either

    def test_deleted_files_stay_deleted(self):
        (self.etc / 'profile').unlink()
        self.run_script()
        self.assertFalse((self.etc / 'profile').exists())

    def test_from_0_1_0_without_a_list(self):
        (self.etc / '.t-linux.sums').unlink()
        (self.share / 'etc-0.1.0.sums').write_text(sums(V1))
        self.run_script()
        self.assertEqual(self.read('init.d/S10a'), 'a2')
        self.assertFalse((self.etc / 'init.d/S20gone').exists())
        self.assertEqual(self.read('.t-linux.sums'), sums(V2))

    def test_interrupted_update_is_finished(self):
        self.fill(self.etc, {'init.d/S10a': 'a2', 'profile.new': 'half'})
        self.run_script()
        self.assertEqual(self.read('profile'), 'p2')
        self.assertFalse((self.etc / 'profile.new').exists())
        self.assertEqual(self.read('.t-linux.sums'), sums(V2))

    def test_failure_is_tried_again(self):
        (self.factory / 'init.d/S10a').unlink()
        self.run_script(code=1)
        self.assertEqual(self.read('init.d/S10a'), 'a1')
        self.assertEqual(self.read('.t-linux.sums'), sums(V1))
        self.image(V2)
        self.run_script()
        self.assertEqual(self.read('init.d/S10a'), 'a2')

    def test_image_without_a_list(self):
        (self.share / 'etc.sums').unlink()
        self.assertEqual(self.run_script(), '')


if __name__ == '__main__':
    unittest.main()
