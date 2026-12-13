#!/usr/bin/env python3
"""Finds hardware loops that the assembler made longer than 256 bytes.

For such a loop the assembler writes LEND itself, with the link-time address of
the end. Position independent code runs at another address, so the loop runs only
once and the result is wrong, without any message. See incident 17 in
DEVELOPMENT.md.

    check_long_loops.py FILE|DIRECTORY...

The bytes are searched, not the disassembly: without .xt.prop, which the image
does not have, objdump loses its place after the literals.
"""
import os
from pathlib import Path
import re
import sys

# rsr.lend aX; wsr.lbeg aX; l32r aX, end; nop; wsr.lend aX; isync; rsr.lcount aX
SEQUENCE = re.compile(
    rb'([\x00-\xf0])\x01\x03\1\x00\x13(?=[\x01\x11\x21\x31\x41\x51\x61\x71\x81\x91\xa1\xb1\xc1\xd1\xe1\xf1])'
    rb'...\xf0\x20\x00\1\x01\x13\x00\x20\x00\1\x02\x03', re.S)


def long_loops(data):
    """Offsets of the long loops in an ELF file, nothing for other files."""
    if data[:4] != b'\x7fELF':
        return []
    return [match.start() for match in SEQUENCE.finditer(data)]


def check(root):
    """(path, offsets) of every file below root that has long loops."""
    root = Path(root)
    paths = [root] if root.is_file() else sorted(
        Path(folder) / name for folder, _, names in os.walk(root) for name in names)
    found = []
    for path in paths:
        if path.is_symlink() or not path.is_file():
            continue
        offsets = long_loops(path.read_bytes())
        if offsets:
            found.append((path, offsets))
    return found


if __name__ == '__main__':
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    bad = [entry for argument in sys.argv[1:] for entry in check(argument)]
    for path, offsets in bad:
        print('%s: hardware loop too long at %s' % (path, ', '.join(map(hex, offsets))))
    sys.exit(1 if bad else 0)
