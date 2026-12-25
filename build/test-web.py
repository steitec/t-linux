#!/usr/bin/env python3
"""apps/web on the PC: in a pseudo terminal, against a server in this test.

Needs gcc and libcurl with its headers; CURL_INCLUDE names another directory for them.
"""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import random
import ssl
import subprocess
import threading
import time
import unittest

from terminal import TerminalTest


class Handler(BaseHTTPRequestHandler):
    def reply(self, body=None):
        self.server.seen.append((self.command, self.path, body))
        page = self.server.pages.get(self.path.split('?')[0])
        if page is None:
            page = (404, 'text/html', b'<title>Gone</title><p>no such page')
        if callable(page):
            page(self)
            return
        if not isinstance(page, tuple):
            page = (200, 'text/html', page)
        status, kind, data = page
        data = data.encode() if isinstance(data, str) else data
        self.send_response(status)
        if status in (302, 303):
            self.send_header('Location', data.decode())
            data = b''
        self.send_header('Content-Type', kind)
        self.send_header('Content-Length', str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        self.reply()

    def do_POST(self):
        self.reply(self.rfile.read(int(self.headers['Content-Length'])).decode())

    def log_message(self, *args):
        pass


class WebTests(TerminalTest):
    name = 'web'

    def setUp(self):
        super().setUp()
        self.url = self.serve()

    def serve(self, cert=None):
        server = ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        server.handle_error = lambda *args: None
        server.daemon_threads = True
        if cert:
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.load_cert_chain(self.dir / f'{cert}.pem', self.dir / f'{cert}.key')
            server.socket = context.wrap_socket(server.socket, server_side=True)
        else:
            self.pages, self.seen = {}, []
        server.pages, server.seen = self.pages, self.seen
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        return f'http{"s" if cert else ""}://localhost:{server.server_address[1]}'

    def print(self, page, kind='text/html', status=0):
        self.pages['/p'] = (200, kind, page)
        done = subprocess.run([self.dir / 'web', '-d', self.url + '/p'], env=self.environment(),
                              capture_output=True, timeout=60)
        self.assertEqual(done.returncode, status, done.stderr.decode())
        return done.stdout.decode()

    def open(self, page, wait=None):
        self.pages['/p'] = page
        self.start(self.url + '/p')
        if wait:
            self.see(wait)

    def request(self, count=1):
        """The newest request, when there have been that many."""
        end = time.time() + 8
        while len(self.seen) < count and time.time() < end:
            self.pump(0.05)
        self.assertGreaterEqual(len(self.seen), count, self.screen.text())
        return self.seen[-1]

    def test_text(self):
        self.assertEqual(self.print('''<!DOCTYPE html><!-- a > b --><title> A &amp; B </title><style>p > a {}</style>
            <h1>Head</h1><p>one  <b>two</b>
            three&nbsp;&auml;&#228;&#xe4;&unknown; &lt;tag&gt; 1 < 2 AT&T<br>next<script>if (a</b) "</p>"</script>
            <ul><li>first<li><p>second</p><ol start=9><li>nine<li>ten</ol></ul>
            <table><tr><th>a</th><td>b</td></tr><tr><td><div>c</div><td><div>d</div><div>e</div></table>
            <pre>x  y\n\n  z\t|</pre><p hidden>shown<div hidden>not<div>shown</div></div><svg><title>no</title></svg><div>end'''),
            '''Head

one two three äää&unknown; <tag> 1 < 2 AT&T
next

* first
* second
  9. nine
  10. ten

a  b
c  d
e

x  y

  z     |

shown
end
''')

    def test_characters(self):
        self.assertEqual(self.print('“q” – … ä\xad\u200b\u202e→'.encode()), '"q" - ... ä->\n')
        self.assertEqual(self.print(b'gr\xfc\xdfe \x93q\x94 \x80'), 'grüße "q" EUR\n')
        self.assertEqual(self.print('<p>&#27;[2J\x1b]0;x\x07 &#x9b;2J \u009b3J &#8238;end'.encode()), "[2J]0;x '2J 3J end\n")

    def test_plain_text(self):
        self.assertEqual(self.print('a <b> &amp;\n  c\n', 'text/plain'), 'a <b> &amp;\n  c\n')
        self.assertEqual(self.print('{"a": 1}', 'application/json'), '{"a": 1}\n')
        self.assertEqual(self.print(b'\x89PNG', 'image/png', status=1), '')

    def test_long_words_and_pages(self):
        text = self.print('<p>' + 'x' * 10000 + '<p>' + 'word ' * 5000)
        self.assertEqual(text.count('x'), 10000)
        self.assertEqual(text.count('word'), 5000)
        self.assertLessEqual(max(map(len, text.split('\n'))), 80)
        text = self.print(''.join(f'<p>number {n} {"y" * 50}</p>' for n in range(60000)))
        self.assertIn('number 5000 ', text)
        self.assertNotIn('number 59999 ', text)
        self.assertIn('is left out', text)

    def test_damaged_pages(self):
        chance = random.Random(1)
        parts = ['<', '>', '</', '<a href="/x">', '</a>', '<table>', '<td>', '<li>', '<ul>', '</ul>', '<pre>', '</pre>', '"', "'", '=',
                 '<!--', '-->', '&', '&#', ';', '&#x110000;', '&#xd800;', '<script>', '</script', '<title>', '<textarea name=a>',
                 '</textarea>', '<select name=s>', '<option value=1>', '</select>', '<form action=/f>', '</form>', '<input name=q>',
                 '<svg>', '</svg>', '<button>', '</button>', '<b>', '</b>', '<h1>', '</h1>', '\n', '\t', ' ', 'text', 'ä', '\x00',
                 '\x01', '\x02\x03', '<img alt="p">', '<iframe src=/f>', '<hr>', '<p ' + 'a' * 300 + '=' + 'b' * 5000 + '>',
                 '<base href="http://[">', '<input type=radio name=r>', '<div hidden>', '</div>', '<meta http-equiv=refresh content="0;url=/r">']
        for _ in range(40):
            page = ''.join(chance.choice(parts) for _ in range(3000)).encode()
            self.print(page + bytes(chance.randrange(256) for _ in range(2000)))

    def test_links(self):
        self.pages['/dir/two'] = '<title>Two</title>page two <a href="../three?a=b&amp;c=d e">on</a>'
        self.pages['/three'] = '<title>Three</title>page three'
        self.open('<title>One</title><p>page one <a href="dir/two">the <b>second</b></a> <a href="#x">jump</a>'
                  '<a href="javascript:x()">no</a><a href=/y></a>' + '<p>line' * 60 + '<h2 id=x>Target</h2>' + '<p>more' * 60,
                  'page one [1]the second [2]jumpno')
        self.type('\033[C')
        self.see('dir/two')
        self.type('\r')
        self.see('page two [1]on')
        self.type('1\r')
        self.see('page three')
        self.assertEqual(self.request(3)[1], '/three?a=b&c=d%20e')
        self.type('b')
        self.see('page two')
        self.type('b')
        self.see('page one')
        self.type('2\r')
        self.see('Target')
        self.see('page one', gone=True)
        count = len(self.seen)
        self.type('b')
        self.see('page one')
        self.assertEqual(len(self.seen), count)     # that was the same page
        self.type('99\r')
        self.see('There is no link 99')
        self.type('q')
        self.assertEqual(self.finish(), 0)

    def test_comes_back_to_the_same_place(self):
        self.pages['/two'] = 'page two'
        self.open(''.join(f'<p>paragraph {n}.' for n in range(100)) + '<a href=/two>on</a>', 'paragraph 0.')
        self.type('   ')
        self.see('paragraph 40.')
        self.see('paragraph 29.', gone=True)
        before = self.screen.text().split('\n')[:-1]
        self.type('1\r')
        self.see('page two')
        self.type('b')
        self.see('paragraph 30.')
        self.assertEqual(self.screen.text().split('\n')[:-1], before)

    def test_reading_and_finding(self):
        self.open('<h1>Top</h1>' + ''.join(f'<p>paragraph {n}.' for n in range(200)) + '<h2>Later</h2><p>GRÜN' + '<p>z' * 50, 'Top')
        self.type('\033[B' * 4)
        self.see('Top', gone=True)
        self.type('h')
        self.see('Later')
        self.type('t/grün\r')
        self.see('GRÜN')
        self.type('n')
        self.see('Not found below: grün')
        self.type('e')
        self.see('100%')
        self.type('\033[A' * 1000)
        self.see('Top')

    def test_nothing_controls_the_terminal(self):
        self.open(b'<title>t\x1b]0;x\x07\xc2\x9b2J</title><a href="/\x1b[2J">one</a><form><input name="n\x1b[2J" value="v\x1b[2J&#27;[3J">'
                  b'<select name=s><option>o&#27;[2J</select></form>two\x1b[2J', 'two[2J')
        self.type('\033[C')
        self.type('\033[C\r')
        self.see('n[2J:')
        for bad in (b'\x1b]', b'\xc2\x9b', b'\x1b[3J'):
            self.assertNotIn(bad, self.raw)
        self.assertEqual(self.raw.count(b'\x1b[2J'), 1)     # our own

    def test_no_way_to_files(self):
        self.open('<a href="file:///etc/passwd">a</a> <a href="mailto:a@b">b</a> <a href="/away">c</a>', '[3]c')
        self.type('1\r')
        self.see('web can not open file:')
        self.type('2\r')
        self.see('web can not open mailto:')
        self.pages['/away'] = (302, 'text/html', 'file:///etc/passwd')
        self.type('3\r')
        self.request(2)
        time.sleep(0.3)
        self.pump(0.3)
        self.assertNotIn('root:', self.screen.text())

    def test_form(self):
        self.pages['/find'] = 'found'
        self.open('''<form action="/find?old=1"><input type=hidden name=h value="1&amp;2"><input name=q value=abc>
            <input type=checkbox name=c checked><input type=checkbox name=d value=x><input type=radio name=r value=1 checked>
            <input type=radio name=r value=2><select name=s><option value=a>Apple<option value=p selected>Pear<option>Plum</select>
            <textarea name=t> long </textarea><input type=submit name=go value=Go><input type=submit name=no value=No></form>''', 'Pear')
        self.see('abc___')
        self.type('1\r')
        self.see('q: abc')
        self.type('\x7fä b\r')
        self.type('3\r' + '5\r' + '6\r' + 'plu\r')
        self.see('<Plum>')
        self.type('8\r')
        self.see('found')
        self.assertEqual(self.request(2)[:2],
                         ('GET', '/find?h=1%262&q=ab%C3%A4+b&c=on&d=x&r=2&s=Plum&t=+long+&go=Go'))

    def test_post_and_single_field(self):
        self.pages['/in'] = (303, 'text/html', '/after')
        self.pages['/after'] = 'thank you'
        self.open('<form action=in method=POST><input name=q><button name=b value=1>Send it</button></form>', 'Send it')
        self.type('\033[C\rhi\r')
        self.see('thank you')
        self.assertIn(('POST', '/in', 'q=hi'), self.seen)

    def test_password(self):
        page = '<form action=/in method=post><input name=u><input type=password name=p><input type=submit></form>'
        self.pages['/in'] = 'you are in'
        self.open(page, '[3]Send')
        self.type('2\rs3cret\r3\r')
        self.see('unencrypted')
        self.type('n\r')
        self.see('Not sent')
        self.assertEqual(len(self.seen), 1)
        self.type('3\ry\r')
        self.see('you are in')
        self.assertEqual(self.request(2)[2], 'u=&p=s3cret')
        self.assertNotIn(b's3cret', self.raw)

    def test_certificates(self):
        good, other = self.serve('good'), self.serve('other')
        self.pages['/s'] = 'secret page'
        self.pages['/t'] = '<title>No</title>wrong page'
        self.start(good + '/s')
        self.see('secret page')
        self.type('g' + other + '/t\r')
        self.see('ertificate')
        self.see('secret page')
        self.assertNotIn(b'wrong page', self.raw)

    def test_slow_page(self):
        go_on = threading.Event()
        self.addCleanup(go_on.set)

        def slow(handler):
            handler.send_response(200)
            handler.send_header('Content-Type', 'text/html')
            handler.end_headers()
            handler.wfile.write(b'<p>beginning <a href=/two>two</a>' + b'<p>x' * 40)
            handler.wfile.flush()
            go_on.wait(20)
        self.pages['/slow'] = slow
        self.pages['/two'] = 'page two'
        self.start(self.url + '/slow')
        self.see('beginning')
        self.type(' ')
        self.see('beginning', gone=True)
        self.type('\033')
        self.see('Stopped')
        self.type('r')
        self.see('KB')
        self.type('1\r')            # a link while it loads
        self.see('page two')
        self.type('b')
        self.see('x')
        self.type('b')              # the way back too
        self.see('web')

    def test_back_before_the_page_came(self):
        go_on = threading.Event()
        self.addCleanup(go_on.set)
        self.pages['/never'] = lambda handler: go_on.wait(20)
        self.open('<a href=/never>on</a> first page', 'first page')
        self.type('1\r')
        self.request(2)
        self.type('b')
        self.see('Stopped')
        self.see('first page')

    def test_first_page(self):
        self.start()
        self.see('Kept pages')
        self.see('______')
        self.type('?')
        self.see('scroll')
        self.pages['/p'] = '<title>A <b> &amp; "c"</title>kept'
        self.type('g' + self.url + '/p\r')
        self.see('kept')
        self.type('m')
        self.see('Kept, s shows it')
        self.type('s')
        self.see('A <b> & "c"')
        self.assertEqual((self.home / '.web').read_text(), f'{self.url}/p A <b> & "c"\n')

    def test_errors(self):
        self.start(self.url + '/none')
        self.see('404 Gone')
        self.type('ghttp://localhost:1/\r')
        self.see('onnect')
        self.see('no such page')
        self.pages['/empty'] = ''
        self.type('g' + self.url + '/empty\r')
        self.see('There is no text on this page')


if __name__ == '__main__':
    unittest.main()
