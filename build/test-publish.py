#!/usr/bin/env python3
"""publish-web-flasher.sh and publish-apps.sh against a local repository."""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent


class PublishTests(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix='publish-'))
        self.addCleanup(shutil.rmtree, self.dir, ignore_errors=True)
        self.repo = self.dir / 'repo'
        self.remote = self.dir / 'remote.git'
        self.env = {**os.environ, 'REMOTE': str(self.remote), 'GIT_CONFIG_GLOBAL': '/dev/null',
                    'GIT_CONFIG_SYSTEM': '/dev/null'}
        for role in ('AUTHOR', 'COMMITTER'):
            self.env.update({f'GIT_{role}_NAME': 'Test', f'GIT_{role}_EMAIL': 'test@example.com'})
        for name in ('build/publish-web-flasher.sh', 'build/publish-apps.sh', 'web/index.html',
                     'docs/t-deck-boot.gif'):
            (self.repo / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(ROOT / name, self.repo / name)
        self.git('init', '-q', '--bare', self.remote, where=self.dir)
        self.git('init', '-q')
        self.git('add', '-A')
        self.git('commit', '-qm', 'first')
        self.release = self.dir / 'release'
        self.release.mkdir()
        self.apps = self.dir / 'apps'
        self.apps.mkdir()
        self.flasher('0.1.0')
        self.app_list(b'one')

    def git(self, *args, where=None):
        return subprocess.run(['git', '-C', str(where or self.repo), *map(str, args)], check=True,
                              capture_output=True, text=True, env=self.env).stdout

    def flasher(self, version):
        for old in self.release.iterdir():
            old.unlink()
        sums = ''
        for part in ('full', 'bootloader', 'firmware', 'linux', 'rootfs'):
            name = f't-linux-v{version}-{part}.bin'
            (self.release / name).write_text(part)
            sums += f'{hashlib.sha256(part.encode()).hexdigest()}  {name}\n'
        (self.release / 'SHA256SUMS').write_text(sums)

    def app_list(self, data, listed=None):
        (self.apps / 'x-1.tar.gz').write_bytes(data)
        (self.apps / 'x.line').write_text('not for the web')
        (self.apps / 'index.txt').write_text('#t-linux-apps 1\n' + '\t'.join(
            ['x', '1', '0.1.0', str(len(data)), '100',
             hashlib.sha256(listed or data).hexdigest(), 'x-1.tar.gz', 'a test']) + '\n')

    def publish(self, script, *args, good=True, **env):
        result = subprocess.run([str(self.repo / 'build' / script), *map(str, args)], text=True,
                                capture_output=True, env={**self.env, **env}, timeout=60)
        self.assertEqual(result.returncode == 0, good, result.stdout + result.stderr)
        self.assertEqual(len(self.git('worktree', 'list').splitlines()), 1)
        return result.stdout

    def web(self, version):
        self.flasher(version)
        return self.publish('publish-web-flasher.sh', f'v{version}', RELEASE_DIR=str(self.release))

    def files(self):
        return set(self.git('ls-tree', '-r', '--name-only', 'gh-pages', where=self.remote).split())

    def test_both_keep_each_other(self):
        self.web('0.1.0')
        self.publish('publish-apps.sh', self.apps)
        self.assertLessEqual({'index.html', 't-linux-v0.1.0-full.bin', 'apps/index.txt', 'apps/x-1.tar.gz'},
                             self.files())
        self.assertNotIn('apps/x.line', self.files())
        self.web('0.2.0')
        self.assertLessEqual({'t-linux-v0.2.0-full.bin', 'apps/index.txt', 'apps/x-1.tar.gz'}, self.files())
        self.assertNotIn('t-linux-v0.1.0-full.bin', self.files())

    def test_old_packages_go(self):
        self.web('0.1.0')
        self.publish('publish-apps.sh', self.apps)
        text = (self.apps / 'index.txt').read_text()
        (self.apps / 'x-1.tar.gz').rename(self.apps / 'x-2.tar.gz')
        (self.apps / 'index.txt').write_text(text.replace('x-1.tar', 'x-2.tar'))
        self.publish('publish-apps.sh', self.apps)
        self.assertIn('apps/x-2.tar.gz', self.files())
        self.assertNotIn('apps/x-1.tar.gz', self.files())

    def test_nothing_new(self):
        self.web('0.1.0')
        self.publish('publish-apps.sh', self.apps)
        self.assertIn('nothing new', self.publish('publish-apps.sh', self.apps))

    def test_wrong_checksum_publishes_nothing(self):
        self.web('0.1.0')
        before = self.git('rev-parse', 'gh-pages', where=self.remote)
        self.app_list(b'one', listed=b'two')
        self.publish('publish-apps.sh', self.apps, good=False)
        self.assertEqual(self.git('rev-parse', 'gh-pages', where=self.remote), before)


if __name__ == '__main__':
    unittest.main()
