#!/usr/bin/env python3
"""Tests of check_long_loops.py."""
from pathlib import Path
import tempfile
import unittest

from check_long_loops import check, long_loops

# from libmbedcrypto of T-Linux 0.1.0, register a8
BAD = bytes.fromhex('178876' '800103' '800013' '81f4ff' 'f02000' '800113' '002000' '800203' '82c801')


class LongLoops(unittest.TestCase):
    def test_found(self):
        self.assertEqual(long_loops(b'\x7fELF' + b'\0' * 12 + BAD), [19])

    def test_other_register(self):
        other = BAD.replace(b'\x80', b'\xa0').replace(b'\x81\xf4', b'\xa1\xf4')
        self.assertEqual(len(long_loops(b'\x7fELF' + other)), 1)

    def test_short_loop_is_fine(self):
        self.assertEqual(long_loops(b'\x7fELF' + BAD[:3] + b'\xf0\x20\x00' * 8), [])

    def test_only_elf_files(self):
        self.assertEqual(long_loops(b'data' + BAD), [])

    def test_directory(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / 'lib').mkdir()
            (root / 'lib/bad.so').write_bytes(b'\x7fELF' + BAD)
            (root / 'lib/good.so').write_bytes(b'\x7fELF')
            (root / 'lib/link.so').symlink_to('bad.so')
            self.assertEqual([path.name for path, _ in check(root)], ['bad.so'])


if __name__ == '__main__':
    unittest.main()
