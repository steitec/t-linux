#!/usr/bin/env python3
"""The command app on the host, with a catalog on a local web server."""
import functools
import hashlib
import http.server
import io
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import threading
import unittest

ROOT = Path(__file__).resolve().parent.parent
SH = os.environ.get('BOARD_SH', 'sh')
OVERLAY = ROOT / 'new-files/board/espressif/esp32s3/rootfs_overlay'


class Quiet(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *args):
        pass


def archive(files):
    data = io.BytesIO()
    with tarfile.open(fileobj=data, mode='w:gz') as tar:
        for name, text in files.items():
            info = tarfile.TarInfo(name)
            info.size = len(text)
            info.mode = 0o755 if name.startswith('bin/') else 0o644
            tar.addfile(info, io.BytesIO(text.encode()))
    return data.getvalue()


class AppTests(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix='app-'))
        self.addCleanup(shutil.rmtree, self.dir, ignore_errors=True)
        for name in ('bin', 'site', 'home', 'etc', 'sys', 'tmp', 'proc'):
            (self.dir / name).mkdir()
        self.apps = self.dir / 'home/apps'
        self.profile = self.dir / 'etc/apps.sh'
        self.site = self.dir / 'site'
        self.lines = {}
        (self.dir / 'version').write_text('0.2.0\n')
        (self.dir / 'proc/meminfo').write_text('MemTotal: 7808 kB\nMemAvailable:    2000 kB\n')
        (self.dir / 'sys/ls').write_text('')
        self.fake('id', 'echo 0')
        self.fake('df', 'echo "Filesystem 1024-blocks Used Available Capacity Mounted on"\n'
                        'echo "card 700000 100 600000 1% /home"')
        text = (OVERLAY / 'usr/bin/app').read_text()
        for old, new in (('/tmp/app.', f'{self.dir}/tmp/app.'), ('/home/apps', self.apps), ('/etc/profile.d/apps.sh', self.profile),
                         ('/usr/share/t-linux/version', self.dir / 'version'),
                         ('/proc/', f'{self.dir}/proc/'),
                         ('/bin /sbin /usr/bin /usr/sbin', self.dir / 'sys')):
            self.assertIn(old, text)
            text = text.replace(old, str(new))
        self.script = self.dir / 'app'
        self.script.write_text(text)
        self.server = http.server.ThreadingHTTPServer(
            ('127.0.0.1', 0), functools.partial(Quiet, directory=str(self.site)))
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)
        self.url = f'http://127.0.0.1:{self.server.server_port}'
        self.publish('hello', '1.0', {'bin/hello': 'old', 'share/hello.txt': 'text'},
                     about='says hello to the world and to everybody else who is there')
        self.publish('other', '2.1', {'bin/other': 'other'}, about='counts sheep')

    def fake(self, name, body):
        path = self.dir / 'bin' / name
        path.write_text('#!/bin/sh\n' + body + '\n')
        path.chmod(0o755)

    def publish(self, name, version, files, about='an app', needs='0.1.0', ram=300, data=None):
        data = archive(files) if data is None else data
        file = f'{name}-{version}.tar.gz'
        (self.site / file).write_bytes(data)
        self.lines[name] = '\t'.join([name, version, needs, str(len(data)), str(ram),
                                      hashlib.sha256(data).hexdigest(), file, about])
        self.write_index()

    def write_index(self, head='#t-linux-apps 1'):
        (self.site / 'index.txt').write_text('\n'.join([head, *self.lines.values()]) + '\n')

    def app(self, *args, code=0, **env):
        result = subprocess.run([SH, str(self.script), *args], capture_output=True, text=True, timeout=60,
                                env={**os.environ, 'PATH': f'{self.dir}/bin:{os.environ["PATH"]}',
                                     'APP_URL': self.url, 'no_proxy': '*', **env})
        self.assertEqual(result.returncode, code, result.stdout + result.stderr)
        return result.stdout + result.stderr

    def tree(self):
        return sorted((str(p.relative_to(self.apps)), p.read_bytes() if p.is_file() else b'')
                      for p in self.apps.rglob('*') if p != self.apps / 'bin') if self.apps.exists() else []

    def unchanged(self, *args, message, **env):
        before = self.tree()
        self.assertIn(message, self.app(*args, code=1, **env))
        self.assertEqual(self.tree(), before)
        self.assertFalse((self.apps / '.new').exists())
        self.assertEqual(list((self.dir / 'tmp').iterdir()), [])

    # search
    def test_search_lists_everything(self):
        out = self.app('search')
        self.assertIn('hello', out)
        self.assertIn('other', out)
        self.assertTrue(all(len(line) <= 53 for line in out.splitlines()), out)
        self.assertEqual(list((self.dir / 'tmp').iterdir()), [])

    def test_search_by_name_and_description(self):
        self.assertNotIn('other', self.app('search', 'HELL'))
        self.assertIn('other', self.app('search', 'sheep'))

    def test_search_takes_the_word_literally(self):
        self.assertIn('Nothing found', self.app('search', '.*', code=1))

    def test_search_into_a_closed_pipe(self):
        real = shutil.which('awk')
        self.fake('awk', f'{real} "$@"; kill -PIPE $$')
        self.assertNotIn('Nothing found', self.app('search'))

    def test_search_without_root(self):
        self.fake('id', 'echo 1000')
        self.assertIn('hello', self.app('search'))

    # install
    def test_install(self):
        out = self.app('install', 'hello')
        self.assertIn('checksum ok', out)
        self.assertIn('/apps/bin/hello', out)
        self.assertEqual((self.apps / 'bin/hello').read_text(), 'old')
        self.assertEqual((self.apps / 'bin/hello').readlink(), Path('../hello/bin/hello'))
        self.assertEqual((self.apps / 'hello/.app').read_text().rstrip('\n'), self.lines['hello'])
        self.assertIn(str(self.apps / 'bin'), self.profile.read_text())
        self.assertFalse((self.apps / '.new').exists())

    def test_install_for_every_user(self):
        old = os.umask(0o077)
        self.addCleanup(os.umask, old)
        self.app('install', 'hello')
        for path in (self.apps, self.apps / 'bin', self.apps / 'hello', self.apps / 'hello/bin/hello'):
            self.assertEqual(path.stat().st_mode & 0o055, 0o055, path)
        self.assertEqual((self.apps / 'hello/share/hello.txt').stat().st_mode & 0o044, 0o044)
        self.assertEqual(self.profile.stat().st_mode & 0o044, 0o044)

    def test_profile_is_kept(self):
        self.profile.write_text('mine')
        self.app('install', 'hello')
        self.assertEqual(self.profile.read_text(), 'mine')

    def test_short_message_when_the_path_is_set(self):
        out = self.app('install', 'hello', PATH=f'{self.dir}/bin:{os.environ["PATH"]}:{self.apps}/bin')
        self.assertIn('Start it with: hello', out)

    def test_install_twice(self):
        self.app('install', 'hello')
        self.assertIn('already installed', self.app('install', 'hello'))

    def test_update(self):
        self.app('install', 'hello')
        self.publish('hello', '1.1', {'bin/hallo': 'new'})
        self.app('install', 'hello')
        self.assertEqual((self.apps / 'bin/hallo').read_text(), 'new')
        self.assertFalse((self.apps / 'bin/hello').is_symlink())
        self.assertFalse((self.apps / 'hello/share').exists())

    def test_interrupted_update_is_put_back(self):
        self.app('install', 'hello')
        new = self.apps / '.new'
        new.mkdir()
        (new / 'name').write_text('hello\n')
        (new / 'pid').write_text('99999999\n')
        (self.apps / 'hello').rename(new / 'old')
        self.app('install', 'other')
        self.assertEqual((self.apps / 'bin/hello').read_text(), 'old')

    def test_interrupted_after_the_swap(self):
        self.app('install', 'hello')
        new = self.apps / '.new'
        (new / 'old/bin').mkdir(parents=True)
        (new / 'name').write_text('hello\n')
        (self.apps / 'bin/hello').unlink()
        self.app('install', 'other')
        self.assertEqual((self.apps / 'bin/hello').read_text(), 'old')

    def test_only_one_at_a_time(self):
        self.app('install', 'hello')
        (self.apps / '.new').mkdir()
        (self.apps / '.new/pid').write_text('77\n')
        (self.dir / 'proc/77').mkdir()
        (self.dir / 'proc/77/cmdline').write_text('/bin/sh\0/usr/bin/app\0install\0')
        self.assertIn('already running', self.app('install', 'other', code=1))
        self.assertTrue((self.apps / '.new').exists())

    def test_wrong_checksum(self):
        (self.site / 'hello-1.0.tar.gz').write_bytes(archive({'bin/hello': 'evil'}))
        self.unchanged('install', 'hello', message='checksum')

    def test_failed_update_keeps_the_old_one(self):
        self.app('install', 'hello')
        self.publish('hello', '1.1', {'bin/hello': 'new'}, data=b'this is no archive')
        self.unchanged('install', 'hello', message='unpack')
        self.assertEqual((self.apps / 'bin/hello').read_text(), 'old')

    def test_archive_missing(self):
        (self.site / 'hello-1.0.tar.gz').unlink()
        self.unchanged('install', 'hello', message='not there')

    def test_no_connection(self):
        self.unchanged('install', 'hello', message='WiFi', APP_URL='http://127.0.0.1:1')
        self.unchanged('search', message='WiFi', APP_URL='http://127.0.0.1:1')

    def curl_fails(self, times, body):
        """curl that does body the first times, then works; counts in calls"""
        self.fake('curl', f'echo x >> {self.dir}/calls\n'
                          f'if [ $(wc -l < {self.dir}/calls) -le {times} ]; then {body}; fi\n'
                          f'exec {shutil.which("curl")} "$@"')
        self.fake('sleep', 'exit 0')

    def calls(self):
        return len((self.dir / 'calls').read_text().splitlines())

    NO_MEMORY = ('echo "curl: (%d) Error reading ca cert file x - mbedTLS: (-0x3F80) '
                 'PK - Memory allocation failed" >&2; exit %d')

    def test_no_memory_for_curl(self):
        for body in ('kill -SEGV $$', self.NO_MEMORY % (77, 77), self.NO_MEMORY % (35, 35), 'exit 27'):
            (self.dir / 'calls').unlink(missing_ok=True)
            self.curl_fails(99, body)
            self.unchanged('search', message='app: not enough free memory')
            self.assertEqual(self.calls(), 4, body)

    def test_memory_comes_back(self):
        for body in ('kill -SEGV $$', self.NO_MEMORY % (77, 77)):
            (self.dir / 'calls').unlink(missing_ok=True)
            self.curl_fails(3, body)
            out = self.app('search')
            self.assertIn('hello', out)
            self.assertNotIn('memory', out)
            self.assertNotIn('egmentation', out)

    def test_cache_is_given_back_before_the_next_try(self):
        (self.dir / 'proc/sys/vm').mkdir(parents=True)
        drop = self.dir / 'proc/sys/vm/drop_caches'
        drop.write_text('0\n')
        self.app('search')
        self.assertEqual(drop.read_text(), '0\n')
        self.curl_fails(1, 'exit 27')
        self.app('search')
        self.assertEqual(drop.read_text(), '3\n')

    def test_other_errors_are_final(self):
        for code, message in ((60, 'secure'), (77, 'secure'), (6, 'WiFi')):
            (self.dir / 'calls').unlink(missing_ok=True)
            self.curl_fails(99, f'echo "curl: ({code}) something" >&2; exit {code}')
            self.unchanged('search', message=message)
            self.assertEqual(self.calls(), 1)

    def test_interrupted_while_loading(self):
        self.curl_fails(99, 'kill -INT $$')
        out = self.app('search', code=130)
        self.assertEqual(self.calls(), 1)
        self.assertNotIn('app:', out)

    def test_date_not_set(self):
        self.fake('curl', 'exit 60')
        self.fake('date', 'echo 1970')
        self.unchanged('search', message='date')

    def test_card_full(self):
        self.fake('df', 'echo head\necho "card 700000 699990 10 100% /home"')
        self.unchanged('install', 'hello', message='space')

    def test_command_of_the_system(self):
        self.publish('bad', '1', {'bin/ls': 'x'})
        self.unchanged('install', 'bad', message='ls')

    def test_command_of_another_app(self):
        self.app('install', 'hello')
        self.publish('bad', '1', {'bin/hello': 'x'})
        self.unchanged('install', 'bad', message='hello')
        self.assertEqual((self.apps / 'bin/hello').read_text(), 'old')

    def test_needs_root(self):
        self.fake('id', 'echo 1000')
        self.unchanged('install', 'hello', message='root')
        self.unchanged('remove', 'hello', message='root')

    def test_unknown_format(self):
        self.write_index('#t-linux-apps 2')
        self.unchanged('install', 'hello', message='newer T-Linux')

    def test_login_page_instead_of_the_list(self):
        (self.site / 'index.txt').write_text('<html>Welcome to the hotel</html>\n')
        self.unchanged('search', message='login page')

    def test_newer_t_linux_needed(self):
        self.publish('late', '1', {'bin/late': 'x'}, needs='0.10.0')
        self.unchanged('install', 'late', message='0.10.0')
        self.publish('late', '1', {'bin/late': 'x'}, needs='0.2')
        self.app('install', 'late')

    def test_names(self):
        for name in ('../hello', '.new', '', 'hel*', 'bin', '-x', 'a b'):
            self.unchanged('install', name, message='name')
            self.unchanged('remove', name, message='name')
        self.unchanged('install', 'nothere', message='app search')

    def test_little_memory(self):
        self.publish('big', '1', {'bin/big': 'x'}, ram=2500)
        self.assertIn('2500 KB', self.app('install', 'big'))
        self.assertTrue((self.apps / 'bin/big').exists())

    # remove, list, usage
    def test_remove(self):
        self.app('install', 'hello')
        self.app('install', 'other')
        self.app('remove', 'hello')
        self.assertFalse((self.apps / 'hello').exists())
        self.assertFalse((self.apps / 'bin/hello').is_symlink())
        self.assertEqual((self.apps / 'bin/other').read_text(), 'other')
        self.assertIn('not installed', self.app('remove', 'hello', code=1))

    def test_list(self):
        self.assertIn('No apps', self.app('list'))
        self.app('install', 'hello')
        self.app('install', 'other')
        self.publish('hello', '1.1', {'bin/hello': 'new'})
        out = self.app('list').splitlines()
        self.assertIn('1.1', next(line for line in out if line.startswith('hello')))
        self.assertNotIn('->', next(line for line in out if line.startswith('other')))

    def test_list_without_connection(self):
        self.app('install', 'hello')
        self.assertIn('hello', self.app('list', APP_URL='http://127.0.0.1:1'))

    def test_usage(self):
        for args in ((), ('fly',), ('install',), ('remove',)):
            self.assertIn('app search', self.app(*args, code=1))


if __name__ == '__main__':
    unittest.main()
