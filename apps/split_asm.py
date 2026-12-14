#!/usr/bin/env python3
"""Splits the assembler output of one large C file into a program and libraries.

    split_asm.py IN.s PROGRAM.s LIBRARY.s...

Without an MMU a program needs one free block for all of its code, and large
ones are rare. A library is loaded for itself. The C file has to be compiled
with its functions and variables global and with -ffunction-sections
-fdata-sections. Each part gets about the same amount of code.
"""
import re
import sys

SECTION = re.compile(r'^\t(\.section\t.*|\.text|\.data|\.bss)$')
TYPE = re.compile(r'^\t\.type\t([^,]+), ?@(function|object)', re.M)
LABEL = re.compile(r'^([.\w$]+):', re.M)
WORD = re.compile(r'[.\w$]+')


def chunks(text):
    """The file header, then one piece per section with what belongs to it."""
    pieces, current, section = [], [], ''
    for line in text.splitlines():
        if SECTION.match(line) and any(LABEL.match(old) for old in current):
            pieces.append('\n'.join(current))
            current = []
        if SECTION.match(line):
            section = line
        elif re.match(r'\t\.(globa?l|type)\t', line) and any(LABEL.match(old) for old in current):
            pieces.append('\n'.join(current))
            current = [section]    # next variable in the same section
        current.append(line)
    pieces.append('\n'.join(current))
    return pieces


def size(piece):
    """The number of instructions."""
    return len(re.findall(r'^\t[a-z]', piece, re.M))


def split(text, count):
    """The parts as text; the first one is the program."""
    pieces = chunks(text)
    code = [p for p in pieces if '\t.section\t.text.' in p]
    share = sum(map(size, code)) / count
    parts = [[] for _ in range(count)]
    number, instructions, rest = 1, 0, []
    for piece in pieces:
        if piece not in code:
            rest.append(piece)
        elif number == count or 'main' in LABEL.findall(piece):
            parts[0].append(piece)
        else:
            parts[number].append(piece)
            instructions += size(piece)
            if instructions >= share:
                number, instructions = number + 1, 0
    # the compiler writes .global of a variable before its section
    known = set(re.findall(r'^\t\.globa?l\t(\S+)', text, re.M))
    # all global variables go into the program, the constants they use as well
    def is_global(piece):
        return bool({name for name, _ in TYPE.findall(piece)} & known)

    parts[0].extend(piece for piece in rest if is_global(piece))
    local = [piece for piece in rest if not is_global(piece)]
    homes = [set() for _ in parts]
    for part, home in zip(parts, homes):
        used = set(WORD.findall('\n'.join(part)))
        found = True
        while found:    # a constant can use another one
            found = [n for n, piece in enumerate(local)
                     if n not in home and used & set(LABEL.findall(piece))]
            home.update(found)
            used.update(WORD.findall('\n'.join(local[n] for n in found)))
    for n, piece in enumerate(local):
        if sum(n in home for home in homes) > 1 and '"aw"' in piece:
            raise SystemExit(f'used by several parts: {LABEL.findall(piece)}')
        for part, home in zip(parts, homes):
            if n in home or not LABEL.findall(piece):
                part.append(piece)
    # what the compiler made out of a function (.part, .constprop) is local so far
    result = []
    for part in parts:
        body = '\n'.join(part)
        for name, kind in TYPE.findall(body):
            if kind == 'function' or name in known:
                body += f'\n\t.globl\t{name}'
        result.append(body + '\n')
    return result


def main():
    with open(sys.argv[1]) as file:
        parts = split(file.read(), len(sys.argv) - 2)
    for path, part in zip(sys.argv[2:], parts):
        with open(path, 'w') as file:
            file.write(part)


if __name__ == '__main__':
    main()
