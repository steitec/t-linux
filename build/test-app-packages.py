#!/usr/bin/env python3
"""The checks and archives of app_packages.py."""
import hashlib
from pathlib import Path
import shutil
import struct
import tarfile
import tempfile
import unittest

from app_packages import check, pack, read_conf, write_index

ROOT = Path(__file__).resolve().parent.parent
LONG_LOOP = bytes.fromhex('800103' '800013' '81f4ff' 'f02000' '800113' '002000' '800203')


def elf(needed=('libc.so.0',), code=4096, stack=61440, extra=b''):
    """A little ELF file with one segment for everything."""
    strings = b'\0' + b''.join(name.encode() + b'\0' for name in needed)
    dynamic, pos = b'', 1
    for name in needed:
        dynamic += struct.pack('<iI', 1, pos)
        pos += len(name) + 1
    start = 52 + 3 * 32
    strings_at = start + len(dynamic) + 16
    dynamic += struct.pack('<iIiI', 5, 0x400000 + strings_at, 0, 0)
    body = dynamic + strings + extra
    body += bytes(code - start - len(body))
    header = b'\x7fELF\x01\x01\x01' + bytes(9) + struct.pack(
        '<HHIIIIIHHHHHH', 2, 94, 1, 0, 52, 0, 0, 52, 32, 3, 0, 0, 0)
    segments = (struct.pack('<8I', 1, 0, 0x400000, 0x400000, code, code, 5, 4096)
                + struct.pack('<8I', 2, start, 0x400000 + start, 0, len(dynamic), len(dynamic), 6, 4)
                + struct.pack('<8I', 0x6474e551, 0, 0, 0, 0, stack, 6, 16))
    return header + segments + body


class PackageTests(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix='packages-'))
        self.addCleanup(shutil.rmtree, self.dir, ignore_errors=True)
        self.tree = self.dir / 'tree'
        (self.tree / 'bin').mkdir(parents=True)
        (self.tree / 'share/licenses').mkdir(parents=True)
        (self.tree / 'share/licenses/x').write_text('free')
        self.out = self.dir / 'out'
        self.out.mkdir()
        self.program = self.tree / 'bin/x'
        self.conf = {'VERSION': '1.0', 'TLINUX': '0.1.0', 'RAM': '100', 'ABOUT': 'a test'}

    def problems(self, **options):
        self.program.write_bytes(elf(**options))
        return ' '.join(check(self.tree, {'libc.so.0'}))

    def test_good_package(self):
        self.assertEqual(self.problems(), '')
        self.assertEqual(self.problems(code=64 * 1024), '')

    def test_own_library(self):
        (self.tree / 'lib').mkdir()
        (self.tree / 'lib/libx.so.1').write_bytes(elf(stack=0))
        self.assertEqual(self.problems(needed=('libx.so.1', 'libc.so.0')), '')

    def test_script(self):
        self.program.write_text('#!/bin/sh\n')
        self.assertEqual(check(self.tree, set()), [])

    def test_problems(self):
        self.assertIn('libfoo.so.1 is not in the image', self.problems(needed=('libc.so.0', 'libfoo.so.1')))
        self.assertIn('the limit is 64', self.problems(code=64 * 1024 + 4))
        self.assertIn('stack of 65536', self.problems(stack=65536))
        self.assertIn('hardware loop', self.problems(extra=LONG_LOOP))

    def test_empty_package(self):
        shutil.rmtree(self.tree / 'share')
        problems = ' '.join(check(self.tree, set()))
        self.assertIn('no program', problems)
        self.assertIn('no licence', problems)

    def test_same_archive_twice(self):
        self.program.write_bytes(elf())
        first = pack(self.tree, 'x', self.conf, self.out).read_bytes()
        self.program.touch()
        self.program.chmod(0o700)
        self.assertEqual(pack(self.tree, 'x', self.conf, self.out).read_bytes(), first)

    def test_archive_and_index(self):
        self.program.write_bytes(elf())
        (self.tree / 'bin/y').symlink_to('x')
        pack(self.tree, 'x', self.conf, self.out)
        self.conf['VERSION'] = '1.1'
        archive = pack(self.tree, 'x', self.conf, self.out)
        write_index(self.out)
        self.assertEqual([p.name for p in self.out.glob('*.gz')], ['x-1.1.tar.gz'])
        data = archive.read_bytes()
        self.assertEqual((self.out / 'index.txt').read_text(), '#t-linux-apps 1\n' + '\t'.join([
            'x', '1.1', '0.1.0', str(len(data)), '100', hashlib.sha256(data).hexdigest(),
            'x-1.1.tar.gz', 'a test']) + '\n')
        with tarfile.open(archive) as tar:
            self.assertEqual({m.name: (m.mode, m.uid) for m in tar if m.isreg()},
                             {'bin/x': (0o755, 0), 'share/licenses/x': (0o644, 0)})
            self.assertEqual(tar.getmember('bin/y').linkname, 'x')

    def test_bad_names_and_fields(self):
        for name in ('../x', 'X', 'bin', ''):
            with self.assertRaises(SystemExit):
                pack(self.tree, name, self.conf, self.out)
        with self.assertRaises(SystemExit):
            pack(self.tree, 'x', {**self.conf, 'ABOUT': 'two\tfields'}, self.out)

    def test_every_recipe_is_complete(self):
        for path in (ROOT / 'apps').glob('*/app.conf'):
            conf = read_conf(path)
            with self.subTest(path.parent.name):
                for key in ('VERSION', 'LICENSE', 'TLINUX', 'RAM', 'ABOUT'):
                    self.assertTrue(conf.get(key), key)
                if 'URL' in conf:
                    self.assertTrue(conf['URL'].startswith('https://'))
                    self.assertTrue(conf.get('SHA256'))
                else:
                    self.assertTrue(list(path.parent.glob('*.c')))
                self.assertTrue((path.parent / 'build.sh').exists())


if __name__ == '__main__':
    unittest.main()
