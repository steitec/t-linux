"""For the tests of our own programs in apps/: they run in a pseudo terminal on the PC.

CURL_INCLUDE names another directory for the headers of libcurl.
"""
import fcntl
import os
from pathlib import Path
import pty
import re
import select
import shutil
import signal
import struct
import subprocess
import tempfile
import termios
import time
import unittest

ROOT = Path(__file__).resolve().parent.parent
ROWS, COLS = 23, 53


class Screen:
    """What the few escape sequences of a program put on a display."""
    def __init__(self):
        self.cells = [[' '] * COLS for _ in range(ROWS)]
        self.x = self.y = 0
        self.rest = ''

    def feed(self, text):
        text, self.rest = self.rest + text, ''
        pos = 0
        while pos < len(text):
            if text[pos] == '\033':
                found = re.compile(r'\033\[([?0-9;]*)([A-Za-z])').match(text, pos)
                if not found:
                    self.rest = text[pos:]
                    return
                args, kind = found.groups()
                if kind == 'H':
                    y, x = (args.split(';') + ['1'])[:2] if args else ('1', '1')
                    self.y, self.x = int(y) - 1, int(x) - 1
                elif kind == 'J':
                    self.cells = [[' '] * COLS for _ in range(ROWS)]
                elif kind == 'K':   # after a full line the cursor is still on its last character
                    x = min(self.x, COLS - 1)
                    self.cells[self.y][x:] = [' '] * (COLS - x)
                elif kind not in 'mhlK':
                    raise AssertionError(f'unexpected sequence {found.group()!r}')
                pos = found.end()
                continue
            if text[pos] not in '\a\r\n':
                assert text[pos] >= ' ', repr(text[pos])
                assert self.x < COLS, 'a line is too long'
                self.cells[self.y][self.x] = text[pos]
                self.x += 1
            pos += 1

    def text(self):
        return '\n'.join(''.join(row).rstrip() for row in self.cells)


class TerminalTest(unittest.TestCase):
    name = None

    @classmethod
    def setUpClass(cls):
        cls.dir = Path(tempfile.mkdtemp(prefix=f'{cls.name}-'))
        cls.addClassCleanup(shutil.rmtree, cls.dir, ignore_errors=True)
        include = os.environ.get('CURL_INCLUDE')
        subprocess.run(['gcc', '-g', '-O1', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover', *([f'-I{include}'] if include else []),
                        ROOT / f'apps/{cls.name}/{cls.name}.c', '-o', cls.dir / cls.name, '-l:libcurl.so.4'],
                       check=True)
        for name in ('good', 'other'):
            subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '2',
                            '-subj', '/CN=localhost', '-addext', 'subjectAltName=DNS:localhost',
                            '-keyout', cls.dir / f'{name}.key', '-out', cls.dir / f'{name}.pem'],
                           check=True, capture_output=True)

    def setUp(self):
        self.home = Path(tempfile.mkdtemp(dir=self.dir))
        self.screen, self.raw = Screen(), b''

    def environment(self):
        return dict(os.environ, HOME=str(self.home), CURL_CA_BUNDLE=str(self.dir / 'good.pem'), TZ='UTC',
                    ASAN_OPTIONS='detect_leaks=0')

    def start(self, *args):
        self.pid, self.fd = pty.fork()
        if not self.pid:
            time.sleep(0.1)
            os.execve(self.dir / self.name, [self.name, *args], self.environment())
        fcntl.ioctl(self.fd, termios.TIOCSWINSZ, struct.pack('4H', ROWS, COLS, 0, 0))
        self.addCleanup(self.stop)

    def stop(self):
        try:
            os.kill(self.pid, signal.SIGKILL)
            os.waitpid(self.pid, 0)
        except (ProcessLookupError, ChildProcessError):
            pass
        os.close(self.fd)

    def pump(self, wait):
        if select.select([self.fd], [], [], wait)[0]:
            try:
                data = os.read(self.fd, 65536)
            except OSError:
                return False
            self.raw += data
            self.screen.feed(data.decode('utf-8', 'surrogateescape'))
            return True
        return False

    def see(self, text, gone=False):
        end = time.time() + 8
        while time.time() < end:
            if (text in self.screen.text()) != gone:
                return
            self.pump(0.05)
        self.fail(f'{text!r} {"still" if gone else "not"} on the screen:\n{self.screen.text()}')

    def type(self, text):
        os.write(self.fd, text.encode())

    def finish(self):
        end = time.time() + 5
        while time.time() < end:
            pid, status = os.waitpid(self.pid, os.WNOHANG)
            if pid:
                return os.waitstatus_to_exitcode(status)
            self.pump(0.05)
        self.fail('still running')
