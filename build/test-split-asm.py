#!/usr/bin/env python3
"""apps/split_asm.py: both parts have what they use, and nothing twice that can change."""
from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / 'apps'))
from split_asm import split  # noqa: E402


def function(name, *uses, extra='\t.global\t{0}\n'):
    body = ''.join(f'\tmovi\ta2, {use}@GOT\n' for use in uses)
    return (f'\t.section\t.text.{name},"ax",@progbits\n{extra.format(name)}'
            f'\t.type\t{name}, @function\n{name}:\n{body}\tret.n\n\t.size\t{name}, .-{name}\n')


def string(label):
    return f'\t.section\t.rodata.str1.1,"aMS",@progbits,1\n{label}:\n\t.string\t"text"\n'


def variable(name, value='0', scope='\t.global\t{0}\n'):
    return (scope.format(name) + f'\t.section\t.data.{name},"aw"\n\t.type\t{name}, @object\n'
            f'{name}:\n\t.word\t{value}\n')


class SplitTests(unittest.TestCase):
    def labels(self, text):
        self.program, self.library = split('\t.file\t"x.c"\n' + text, 2)
        return [set(re.findall(r'^([.\w]+):', part, re.M)) for part in (self.program, self.library)]

    def test_main_stays_in_the_program(self):
        program, library = self.labels(function('main', 'a', 'b') + function('a') + function('b'))
        self.assertIn('main', program)
        self.assertTrue(library)
        self.assertEqual(program | library, {'main', 'a', 'b'})
        self.assertFalse(program & library)

    def test_constants_go_where_they_are_used(self):
        program, library = self.labels(string('.LC1') + function('a', '.LC1') + string('.LC2')
                                       + function('main', '.LC1', '.LC2'))
        self.assertEqual((program, library), ({'main', '.LC1', '.LC2'}, {'a', '.LC1'}))

    def test_constants_of_variables_and_of_constants(self):
        table = '\t.section\t.rodata\n\t.align\t4\n.L9:\n\t.word\t.LC5\n'
        program, library = self.labels(
            string('.LC3') + string('.LC5') + table + function('a', '.L9', 'list') + function('main')
            + variable('list', '.LC3') + variable('last'))
        self.assertEqual(program, {'main', 'list', 'last', '.LC3'})
        self.assertEqual(library, {'a', '.L9', '.LC5'})

    def test_three_parts(self):
        text = ''.join(function(name, 'x', 'x') for name in ('main', 'a', 'b'))
        parts = split('\t.file\t"x.c"\n' + text, 3)
        self.assertEqual([re.findall(r'^(\w+):', part, re.M) for part in parts], [['main'], ['a'], ['b']])

    def test_local_variable_of_one_function(self):
        _, library = self.labels(function('a', 'count.1') + function('main')
                                 + variable('count.1', scope=''))
        self.assertIn('count.1', library)

    def test_local_variable_in_both_parts_is_refused(self):
        with self.assertRaises(SystemExit):
            self.labels(function('a', 'count.1') + function('main', 'count.1')
                        + variable('count.1', scope=''))

    def test_part_of_a_function_becomes_global(self):
        self.labels(function('a.part.0', extra='') + function('main', 'a.part.0'))
        self.assertIn('\t.globl\ta.part.0', self.library)


if __name__ == '__main__':
    unittest.main()
