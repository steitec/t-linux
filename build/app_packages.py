#!/usr/bin/env python3
"""Checks packages for the app catalog and writes the archives and the list.

    app_packages.py pack --name NAME --tree DIR --conf app.conf --libs FILE --out DIR
    app_packages.py index --out DIR

FILE has the names of the libraries in the image, one per line. Used by
build/build-apps.sh; the rules are in docs/design/specs/2026-12-13-app-catalog-design.md.
"""
import argparse
import gzip
import hashlib
import io
from pathlib import Path
import re
import shlex
import struct
import sys
import tarfile

from check_long_loops import long_loops

HEAD = '#t-linux-apps 1'
# After some time there is no larger free block, however much memory is free.
SEGMENT_LIMIT = 64 * 1024
STACK = 61440


def read_conf(path):
    """NAME=value lines as the shell reads them, without running anything."""
    conf = {}
    for word in shlex.split(Path(path).read_text(), comments=True):
        key, _, value = word.partition('=')
        conf[key] = value
    return conf


def elf_info(data):
    """Needed libraries, size of the largest segment, size of the stack."""
    phoff, = struct.unpack_from('<I', data, 28)
    phsize, phnum = struct.unpack_from('<HH', data, 42)
    segments = [struct.unpack_from('<8I', data, phoff + n * phsize) for n in range(phnum)]
    loads = [s for s in segments if s[0] == 1]

    def offset(address):
        for _, start, virtual, _, size, *_ in loads:
            if virtual <= address < virtual + size:
                return start + address - virtual
        raise ValueError('address outside of the file')

    needed, strings = [], None
    for kind, start, _, _, size, *_ in segments:
        if kind != 2:
            continue
        for pos in range(start, start + size, 8):
            tag, value = struct.unpack_from('<iI', data, pos)
            if tag == 0:
                break
            if tag == 1:
                needed.append(value)
            elif tag == 5:
                strings = offset(value)
    names = [data[strings + n:data.index(b'\0', strings + n)].decode() for n in needed]
    # the kernel takes whole pages
    largest = max(((s[5] + s[2] % 4096 + 4095) // 4096 * 4096 for s in loads), default=0)
    stack = next((s[5] for s in segments if s[0] == 0x6474e551), 0)
    return names, largest, stack


def check(tree, libs):
    """What is wrong with a package, as a list of sentences."""
    tree = Path(tree)
    problems = []
    libs = set(libs) | {path.name for path in (tree / 'lib').glob('*')}
    if not any((tree / 'bin').glob('*')):
        problems.append('no program in bin/')
    if not any((tree / 'share/licenses').glob('*')):
        problems.append('no licence in share/licenses/')
    for path in sorted(tree.rglob('*')):
        if path.is_symlink() or not path.is_file():
            continue
        data = path.read_bytes()
        if data[:4] != b'\x7fELF':
            continue
        name = path.relative_to(tree)
        needed, largest, stack = elf_info(data)
        problems += [f'{name}: {lib} is not in the image' for lib in needed if lib not in libs]
        if largest > SEGMENT_LIMIT:
            problems.append(f'{name}: {largest // 1024} KB in one piece, the limit is {SEGMENT_LIMIT // 1024}')
        if stack != STACK and path.parent.name == 'bin':
            problems.append(f'{name}: stack of {stack} bytes instead of {STACK}')
        if long_loops(data):
            problems.append(f'{name}: hardware loop over 256 bytes')
    return problems


def pack(tree, name, conf, out):
    """Writes the archive, the same bytes for the same files, and its line for the list."""
    tree, out = Path(tree), Path(out)
    if not re.fullmatch(r'[a-z0-9][a-z0-9+-]*', name) or name == 'bin':
        raise SystemExit(f'{name}: not a valid name')
    fields = [conf['VERSION'], conf['TLINUX'], conf['RAM'], conf['ABOUT']]
    if any(not field or '\t' in field or '\n' in field for field in fields):
        raise SystemExit(f'{name}: empty or damaged field in app.conf')
    data = io.BytesIO()
    with tarfile.open(fileobj=data, mode='w', format=tarfile.USTAR_FORMAT) as tar:
        for path in sorted(tree.rglob('*')):
            info = tar.gettarinfo(path, str(path.relative_to(tree)))
            info.uid = info.gid = info.mtime = 0
            info.uname = info.gname = ''
            info.mode = 0o755 if path.is_dir() or path.parent.name == 'bin' else 0o644
            if info.isreg():
                with path.open('rb') as file:
                    tar.addfile(info, file)
            else:
                tar.addfile(info)
    archive = out / f'{name}-{conf["VERSION"]}.tar.gz'
    for old in out.glob(f'{name}-*.tar.gz'):
        old.unlink()
    archive.write_bytes(gzip.compress(data.getvalue(), 9, mtime=0))
    (out / f'{name}.line').write_text('\t'.join([
        name, conf['VERSION'], conf['TLINUX'], str(archive.stat().st_size), conf['RAM'],
        hashlib.sha256(archive.read_bytes()).hexdigest(), archive.name, conf['ABOUT']]) + '\n')
    return archive


def write_index(out):
    lines = [path.read_text() for path in sorted(Path(out).glob('*.line'))]
    (Path(out) / 'index.txt').write_text(HEAD + '\n' + ''.join(lines))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('action', choices=('pack', 'index'))
    for name in ('name', 'tree', 'conf', 'libs', 'out'):
        parser.add_argument('--' + name)
    args = parser.parse_args()
    if args.action == 'index':
        write_index(args.out)
        return
    problems = check(args.tree, set(Path(args.libs).read_text().split()))
    if problems:
        sys.exit('\n'.join(f'{args.name}: {problem}' for problem in problems))
    print(pack(args.tree, args.name, read_conf(args.conf), args.out))


if __name__ == '__main__':
    main()
