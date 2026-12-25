#!/usr/bin/env python3
"""apps/irc on the PC: in a pseudo terminal, against a server in this test.

Needs gcc and libcurl with its headers; CURL_INCLUDE names another directory for them.
"""
import base64
import os
import select
import socket
import ssl
import time
import unittest

from terminal import TerminalTest


class IrcTests(TerminalTest):
    name = 'irc'

    def setUp(self):
        super().setUp()
        self.listener = socket.create_server(('127.0.0.1', 0))
        self.listener.settimeout(10)
        self.addCleanup(self.listener.close)
        self.port = self.listener.getsockname()[1]
        self.lines = b''

    def config(self, *lines):
        (self.home / '.irc').write_text('\n'.join([f'server localhost:{self.port}', 'nick tom', *lines]) + '\n')

    def accept(self, cert=None):
        self.conn, _ = self.listener.accept()
        self.addCleanup(self.conn.close)
        self.conn.settimeout(8)
        if cert:
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.load_cert_chain(self.dir / f'{cert}.pem', self.dir / f'{cert}.key')
            self.conn = context.wrap_socket(self.conn, server_side=True)
            self.addCleanup(self.conn.close)
        self.lines = b''

    def expect(self, line):
        """Reads up to this line of the program; returns what came before."""
        seen = []
        while True:
            while b'\r\n' not in self.lines:
                data = self.conn.recv(4096)
                self.assertTrue(data, f'closed, {line!r} never came: {seen}')
                self.lines += data
            got, self.lines = self.lines.split(b'\r\n', 1)
            if got.decode() == line:
                return seen
            seen.append(got.decode())

    def send(self, *lines):
        for line in lines:
            self.conn.sendall((line if isinstance(line, bytes) else line.encode()) + b'\r\n')

    def online(self, *config):
        self.config('plain', 'join #a', *config)
        self.start()
        self.accept()
        self.expect('USER tom 0 * :tom')
        self.send(':srv 001 tom :Welcome')
        self.expect('JOIN #a')
        self.send(':tom!t@h JOIN #a')
        self.see('You are in #a')

    def test_talk(self):
        self.online()
        self.send(':ann!a@h PRIVMSG #a :Grüße an alle')
        self.see('ann: Grüße an alle')
        self.type('hällo x\x7fwelt\r')
        self.expect('PRIVMSG #a :hällo welt')
        self.see('tom: hällo welt')
        self.type('/me waves\r')
        self.expect('PRIVMSG #a :\001ACTION waves\001')
        self.see('* tom waves')
        self.type('an\t')
        self.see('> ann:')
        self.type('hi\r')
        self.expect('PRIVMSG #a :ann: hi')
        self.type('/quit bye\r')
        self.expect('QUIT :bye')
        self.assertEqual(self.finish(), 0)

    def test_windows_and_news(self):
        self.online()
        self.send(':bob!b@h PRIVMSG tom :psst')
        self.see('!3:bob')
        self.type('\t')
        self.see('bob: psst')
        self.type('yes\r')
        self.expect('PRIVMSG bob :yes')
        self.type('\033[D')
        self.see(' #a 2/3')
        self.type('/close\r')
        self.expect('PART #a')
        self.see(' bob 2/2')
        for n in range(12):
            self.send(f':u{n}!b@h PRIVMSG tom :m{n}')
        self.type('\0331')
        self.see('u11: m11')

    def test_nothing_controls_the_terminal(self):
        self.online()
        self.send(b':e\x1b[2J!v@h PRIVMSG #a :one\x1b]0;x\x07 \xc2\x9b2J \x0304,12red\x0f \xff \xe2\x80\xaeend')
        self.see('one]0;x')
        self.see('red ÿ end')
        self.assertNotIn(b'\x1b]', self.raw)
        self.assertNotIn(b'\xc2\x9b', self.raw)
        self.assertNotIn(b'\xe2\x80\xae', self.raw)

    def test_long_lines(self):
        self.online()
        words = ' '.join(f'word{n}' for n in range(60))
        self.send(f':ann!a@h PRIVMSG #a :{words}', ':ann!a@h PRIVMSG #a :' + 'x' * 5000, ':ann!a@h PRIVMSG #a :after')
        self.see('ann: after')
        self.send(':ann!a@h PRIVMSG #a :' + 'y' * 39 + 'END')
        self.see('ann: ' + 'y' * 39 + 'END')
        self.type('ä' * 450 + '\r')
        self.expect('PRIVMSG #a :' + 'ä' * 200)
        self.expect('PRIVMSG #a :' + 'ä' * 200)
        self.expect('PRIVMSG #a :' + 'ä' * 50)

    def test_scrolling(self):
        self.online()
        self.send(*(f':ann!a@h PRIVMSG #a :line {n}.' for n in range(600)))
        self.see('line 599.')
        self.type('\033[5~')
        self.see('line 599.', gone=True)
        self.see('below: more')
        top = self.screen.text().split('\n')[0]
        self.send(':ann!a@h PRIVMSG #a :newest')
        time.sleep(0.3)
        self.pump(0.3)
        self.assertEqual(self.screen.text().split('\n')[0], top)
        self.type('\033[A' * 2000)
        time.sleep(0.5)
        self.type('\033[6~' * 100)
        self.see('newest')

    def test_ping_and_other_requests(self):
        self.online()
        self.send('PING :abc')
        self.expect('PONG :abc')
        self.send(':ann!a@h PRIVMSG tom :\001VERSION\001')
        self.expect('NOTICE ann :\001VERSION irc of T-Linux\001')
        self.send(':srv 353 tom = #a :@tom ann bob', ':srv 366 tom #a :End')
        self.see('3 users')
        self.send(':srv 471', ':', '@', '@x', ':x', 'PRIVMSG', ':a PRIVMSG #a', 'JOIN', '353', ':tom!t@h KICK #a tom')
        self.send(':ann!a@h PRIVMSG #a :still there')
        self.see('still there')

    def test_name_taken(self):
        self.config('plain')
        self.start()
        self.accept()
        self.expect('NICK tom')
        self.send(':srv 433 * tom :in use')
        self.expect('NICK tom_')

    def test_comes_back(self):
        self.online()
        self.type('/join #b key\r')
        self.expect('JOIN #b key')
        self.conn.close()
        self.see('again in 5 seconds')
        self.type('lost\r')
        self.see('this was not sent: lost')
        self.accept()
        self.expect('USER tom 0 * :tom')
        self.send(':srv 001 tom :Welcome')
        self.expect('JOIN #a')
        self.expect('JOIN #b key')

    def test_password_with_tls(self):
        self.config('password s3 cret', 'join #a')
        self.start()
        self.accept('good')
        self.expect('CAP REQ :sasl')
        self.send(':srv CAP * ACK :sasl')
        self.expect('AUTHENTICATE PLAIN')
        self.send('AUTHENTICATE +')
        self.expect('AUTHENTICATE ' + base64.b64encode(b'\0tom\0s3 cret').decode())
        self.send(':srv 903 tom :ok')
        self.expect('CAP END')
        self.send(':srv 001 tom :Welcome')
        self.expect('JOIN #a')
        self.assertNotIn(b's3 cret', self.raw)

    def test_password_without_sasl(self):
        self.config('password pw')
        self.start()
        self.accept('good')
        self.send(':srv 421 tom CAP :Unknown', ':srv 001 tom :Welcome')
        self.expect('PRIVMSG NickServ :IDENTIFY pw')

    def test_password_stays_here_without_tls(self):
        self.online('password pw')
        self.send('AUTHENTICATE +', 'PING :x')
        self.assertEqual(self.expect('PONG :x'), [])

    def test_wrong_certificate(self):
        self.config('password pw')
        self.start()
        with self.assertRaises((ssl.SSLError, ConnectionError, AssertionError)):
            self.accept('other')
            self.expect('NICK tom')
        self.see('again in 5 seconds')

    def test_setup(self):
        self.start()
        for question, answer in (('Server', f'localhost:{self.port}'), ('Your name', 'bad name'), ('Your name', 'tom'),
                                 ('Password', 'pw'), ('Channels', '#a b')):
            end = time.time() + 5
            while question.encode() not in self.raw and time.time() < end:
                if select.select([self.fd], [], [], 0.1)[0]:
                    self.raw += os.read(self.fd, 4096)
            self.assertIn(question.encode(), self.raw)
            self.raw = b''
            self.type(answer + '\n')
        self.accept('good')
        path = self.home / '.irc'
        self.assertEqual(path.stat().st_mode & 0o777, 0o600)
        self.assertEqual(path.read_text().split('\n')[1:],
                         [f'server localhost:{self.port}', 'nick tom', 'password pw', 'join #a', 'join #b', ''])


if __name__ == '__main__':
    unittest.main()
