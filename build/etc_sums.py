#!/usr/bin/env python3
"""The list for usr/sbin/etc-update: checksums of the files in the factory /etc.

Usage: etc_sums.py ROOTFS-TREE
"""
import hashlib
from pathlib import Path
import sys

# The accounts belong to the user from the first login on.
SKIP = {'passwd', 'shadow', 'group', '.t-linux.sums'}


def etc_sums(tree):
    etc = Path(tree) / 'etc'
    names = sorted(str(path.relative_to(etc)) for path in etc.rglob('*')
                   if path.is_file() and not path.is_symlink())
    return ''.join('%s  %s\n' % (hashlib.sha256((etc / name).read_bytes()).hexdigest(), name)
                   for name in names if name not in SKIP)


if __name__ == '__main__':
    sys.stdout.write(etc_sums(sys.argv[1]))
