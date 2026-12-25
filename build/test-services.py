#!/usr/bin/env python3
"""Small board scripts on the host: S01clock, 50-set-clock, use-shell, S46blewifi,
ble-prov, usb-console, S47usbconsole and sd. Absolute paths are pointed at a temp
dir and kill at a fake, so nothing here touches the host."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parent.parent
SH = os.environ.get('BOARD_SH', 'sh')
OVERLAY = ROOT / 'new-files/board/espressif/esp32s3/rootfs_overlay'


class Base(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix='services-'))
        self.addCleanup(shutil.rmtree, self.dir, ignore_errors=True)
        self.bin = self.dir / 'bin'
        self.bin.mkdir()
        self.log = self.dir / 'calls'
        self.log.write_text('')
        self.fake('id', 'echo 0')
        self.fake('fakekill', 'echo "kill $*" >> %s' % self.log)
        self.env = {**os.environ, 'PATH': f'{self.bin}:{os.environ["PATH"]}'}

    def fake(self, name, body):
        path = self.bin / name
        path.write_text('#!/bin/sh\n' + body + '\n')
        path.chmod(0o755)

    def install(self, rel, paths=()):
        text = (OVERLAY / rel).read_text()
        for old, new in paths:
            text = text.replace(old, str(new))
        text = re.sub(r'(?<![\w-])kill (?=[-"$])', 'fakekill ', text)
        self.assertIsNone(re.search(r'(?<![\w-])kill\b', text), f'{rel} would signal a host process')
        path = self.dir / Path(rel).name
        path.write_text(text)
        path.chmod(0o755)
        return path

    def run_script(self, path, *args, env=None):
        return subprocess.run([SH, str(path), *args], capture_output=True, text=True,
                              env={**self.env, **(env or {})}, timeout=30)

    def calls(self):
        return self.log.read_text()


class ClockTests(Base):
    def setUp(self):
        super().setUp()
        self.stamp = self.dir / 'clock'
        self.fake('date', f'''case "$*" in
"-u +%s") echo "$NOW" ;;
"-u -s @"*) echo "set $3" >> {self.log} ;;
*) echo 2026-10-05 ;;
esac''')
        self.script = self.install('etc/init.d/S01clock', [
            ('/run/flash-home/.clock', self.stamp), ('/home/.clock', self.stamp)])

    def test_a_newer_stamp_sets_the_clock(self):
        self.stamp.write_text('1790000000\n')
        r = self.run_script(self.script, 'start', env={'NOW': '10'})
        self.assertEqual(r.returncode, 0)
        self.assertIn('set @1790000000', self.calls())
        self.assertIn('Clock restored', r.stdout)

    def test_an_older_or_broken_stamp_is_left_alone(self):
        for saved in ('5\n', 'garbage\n', '\n', '17x9\n'):
            self.stamp.write_text(saved)
            r = self.run_script(self.script, 'start', env={'NOW': '1790000000'})
            self.assertEqual((r.returncode, r.stdout), (0, ''), saved)
        self.assertEqual(self.calls(), '')

    def test_no_stamp_is_fine(self):
        self.assertEqual(self.run_script(self.script, 'start', env={'NOW': '1'}).returncode, 0)

    def test_stop_saves_now_and_never_fails(self):
        r = self.run_script(self.script, 'stop', env={'NOW': '1791234567'})
        self.assertEqual(r.returncode, 0)
        self.assertEqual(self.stamp.read_text(), '1791234567\n')
        self.stamp.unlink()
        self.stamp.mkdir()
        self.assertEqual(self.run_script(self.script, 'stop', env={'NOW': '1'}).returncode, 0)


class NtpHookTests(Base):
    def setUp(self):
        super().setUp()
        self.ntpd = self.bin / 'ntpd'
        self.fake('ntpd', f'echo "ntpd $*" >> {self.log}; exit ${{NTP_RC:-0}}')
        self.fake('date', 'case "$*" in "+%Y") echo "$YEAR" ;; *) echo "Mon Oct 5 2026" ;; esac')
        self.netlog = self.dir / 'network.log'
        self.pidfile = self.dir / 'ntpd.pid'
        self.script = self.install('usr/share/udhcpc/default.script.d/50-set-clock',
                                   [('/usr/sbin/ntpd', self.ntpd), ('/var/log/network.log', self.netlog),
                                    ('/run/set-clock.ntpd.pid', self.pidfile),
                                    ('/run/clock-set', self.dir / 'clock-set')])

    def wait_for(self, text):
        end = time.time() + 10
        while time.time() < end:
            if self.netlog.exists() and text in self.netlog.read_text():
                return
            time.sleep(0.05)
        self.fail(f'{text!r} never reached the log: {self.netlog.read_text() if self.netlog.exists() else None}')

    def test_bound_asks_ntp_and_logs_the_result(self):
        self.assertEqual(self.run_script(self.script, 'bound', env={'YEAR': '1970'}).returncode, 0)
        self.wait_for('clock: set to')
        self.assertIn('ntpd -n -q -p pool.ntp.org', self.calls())
        self.assertTrue((self.dir / 'clock-set').exists())

    def test_a_failed_ntp_says_so(self):
        self.run_script(self.script, 'bound', env={'YEAR': '1970', 'NTP_RC': '1'})
        self.wait_for('NTP did not answer')
        self.assertFalse((self.dir / 'clock-set').exists())

    def test_renew_only_asks_while_the_clock_is_wrong(self):
        self.run_script(self.script, 'renew', env={'YEAR': '2026'})
        time.sleep(0.3)
        self.assertNotIn('ntpd', self.calls())
        self.run_script(self.script, 'renew', env={'YEAR': '1970'})
        self.wait_for('clock: set to')

    def test_other_events_do_nothing(self):
        for event in ('deconfig', 'leasefail', 'nak'):
            self.assertEqual(self.run_script(self.script, event, env={'YEAR': '1970'}).returncode, 0)
        time.sleep(0.3)
        self.assertEqual(self.calls(), '')

    def test_a_previous_run_is_stopped_first(self):
        self.pidfile.write_text('4242\n')
        self.run_script(self.script, 'bound', env={'YEAR': '1970'})
        self.wait_for('clock: set to')
        self.assertIn('kill 4242', self.calls())


class UseShellTests(Base):
    def setUp(self):
        super().setUp()
        self.home = self.dir / 'home'
        self.home.mkdir()
        self.bash = self.dir / 'bash'
        self.dash = self.dir / 'dash'
        for p in (self.bash, self.dash):
            p.write_text('')
            p.chmod(0o755)
        self.script = self.install('usr/bin/use-shell', [('/bin/bash', self.bash), ('/usr/bin/dash', self.dash)])

    def use(self, *args, home=True):
        env = {'HOME': str(self.home)} if home else {'HOME': ''}
        return self.run_script(self.script, *args, env=env)

    def test_status_defaults_to_bash_and_follows_the_choice(self):
        self.assertIn('preference: bash', self.use().stdout)
        self.assertEqual(self.use('dash').returncode, 0)
        self.assertEqual((self.home / '.shell').read_text(), 'dash\n')
        self.assertIn('preference: dash', self.use('status').stdout)
        self.use('bash')
        self.assertEqual((self.home / '.shell').read_text(), 'bash\n')

    def test_a_missing_shell_or_home_is_refused(self):
        self.dash.unlink()
        r = self.use('dash')
        self.assertEqual(r.returncode, 1)
        self.assertIn('not installed', r.stderr)
        self.assertFalse((self.home / '.shell').exists())
        self.assertEqual(self.use('bash', home=False).returncode, 1)
        self.assertEqual(self.use('zsh').returncode, 2)


class BleTests(Base):
    def setUp(self):
        super().setUp()
        self.ble = self.dir / 'esp-ble'
        self.ble.write_text('')
        self.prov = self.dir / 'ble-prov.d'
        self.wpa = self.dir / 'wpa_supplicant.conf'
        self.fake('start-stop-daemon', f'echo "ssd $*" >> {self.log}; '
                                       f'case "$*" in *-K*-t*) [ -e {self.dir}/running ] ;; esac')
        self.fake('sleep', 'exit 0')
        paths = [('/dev/esp-ble', self.ble), ('/etc/ble-prov', self.prov),
                 ('/etc/wpa_supplicant.conf', self.wpa), ('/var/run/', f'{self.dir}/')]
        self.init = self.install('etc/init.d/S46blewifi', paths)
        self.cmd = self.install('usr/sbin/ble-prov', paths + [('/etc/init.d/S46blewifi', self.init)])

    def started(self):
        return 'ssd -S' in self.calls()

    def test_starts_only_until_wifi_is_configured(self):
        r = self.run_script(self.init, 'start')
        self.assertTrue(self.started())
        self.log.write_text('')
        self.wpa.write_text('network={}\n')
        r = self.run_script(self.init, 'start')
        self.assertIn('not started (wifi already configured', r.stdout)
        self.assertFalse(self.started())

    def test_no_ble_device_means_nothing(self):
        self.ble.unlink()
        r = self.run_script(self.init, 'start')
        self.assertEqual((r.returncode, r.stdout), (0, ''))
        self.assertFalse(self.started())

    def test_on_off_auto_switch_the_files_and_the_service(self):
        self.wpa.write_text('network={}\n')
        r = self.run_script(self.cmd, 'on')
        self.assertTrue((self.prov / 'always').exists())
        self.assertTrue(self.started())
        self.assertIn('setting: on', self.run_script(self.cmd, 'status').stdout)
        self.log.write_text('')
        self.run_script(self.cmd, 'off')
        self.assertTrue((self.prov / 'never').exists())
        self.assertFalse((self.prov / 'always').exists())
        self.assertIn('ssd -K', self.calls())
        self.log.write_text('')
        r = self.run_script(self.init, 'start')
        self.assertFalse(self.started())
        self.assertIn('disabled (ble-prov on', self.run_script(self.init, 'status').stdout)
        self.run_script(self.cmd, 'auto')
        self.assertEqual(sorted(p.name for p in self.prov.iterdir()), [])
        self.assertIn('setting: auto', self.run_script(self.cmd, 'status').stdout)

    def test_status_says_running(self):
        (self.dir / 'running').write_text('')
        self.assertIn('BLE WiFi setup: running', self.run_script(self.init, 'status').stdout)

    def test_bad_argument(self):
        self.assertEqual(self.run_script(self.cmd, 'maybe').returncode, 1)


class UsbConsoleTests(Base):
    def setUp(self):
        super().setUp()
        self.tab = self.dir / 'inittab'
        self.tab.write_text('::sysinit:/etc/init.d/rcS\nconsole::respawn:/sbin/getty -L console 0 vt100\n')
        self.fake('pidof', 'exit 1')
        self.fake('sleep', 'exit 0')
        self.cmd = self.install('usr/sbin/usb-console', [('/etc/inittab', self.tab)])
        self.init = self.install('etc/init.d/S47usbconsole', [('/etc/inittab', self.tab)])

    def test_on_adds_one_getty_and_off_comments_it(self):
        self.assertIn('kernel messages only', self.run_script(self.cmd, 'status').stdout)
        self.assertEqual(self.run_script(self.cmd, 'on').returncode, 0)
        self.assertEqual(self.tab.read_text().count('ttyGS3::respawn'), 1)
        self.assertIn('kill -HUP 1', self.calls())
        self.assertIn('already enabled', self.run_script(self.cmd, 'on').stdout)
        self.assertEqual(self.tab.read_text().count('ttyGS3::'), 1)
        self.run_script(self.cmd, 'off')
        self.assertIn('#ttyGS3::respawn', self.tab.read_text())
        self.run_script(self.cmd, 'on')
        self.assertEqual(self.tab.read_text().count('ttyGS3::'), 1)
        self.assertIn('login enabled', self.run_script(self.cmd, 'status').stdout)

    def test_boot_only_pokes_init_when_enabled(self):
        self.run_script(self.init, 'start')
        self.assertEqual(self.calls(), '')
        self.run_script(self.cmd, 'on')
        self.log.write_text('')
        self.assertEqual(self.run_script(self.init, 'start').returncode, 0)
        self.assertIn('kill -HUP 1', self.calls())


class SdTests(Base):
    """A regular file stands in for the card: -b is turned into -e."""

    def setUp(self):
        super().setUp()
        self.mounts = self.dir / 'mounts'
        self.mounts.write_text('')
        self.card = self.dir / 'mmcblk0'
        self.media = self.dir / 'media'
        self.media.mkdir()
        self.script = self.install('usr/bin/sd', [
            ('/proc/mounts', self.mounts), ('/dev/mmcblk0', self.card),
            ('/media', self.media), ('[ -b ', '[ -e '), ('[ ! -b ', '[ ! -e ')])
        # the real values of the hotplug event
        self.script.write_text(self.script.read_text().replace(
            f'mmcblk0|{self.card})', 'mmcblk0|/dev/mmcblk0)'))
        self.fake('mount', f'echo "mount $*" >> {self.log}\n'
                           f'for d; do :; done\n'
                           f'echo "{self.card}p1 $d vfat rw 0 0" > {self.mounts}')
        self.fake('umount', f'echo "umount $*" >> {self.log}\n: > {self.mounts}')
        self.fake('logger', 'cat > /dev/null')
        self.fake('df', 'echo head; echo usage')

    def sd(self, *args, **env):
        return subprocess.run([SH, str(self.script), *args], text=True,
                              capture_output=True, timeout=30,
                              env={**self.env, **env})

    def insert(self):
        self.card.write_text('')
        Path(f'{self.card}p1').write_text('')

    def test_mount_needs_a_card(self):
        result = self.sd('mount')
        self.assertEqual(result.returncode, 1)
        self.assertIn('No SD card', result.stderr)
        self.assertEqual(self.log.read_text(), '')

    def test_mount_takes_the_first_partition_once(self):
        self.insert()
        self.assertEqual(self.sd('mount').returncode, 0)
        self.assertEqual(self.sd('mount').returncode, 0)
        calls = self.log.read_text().splitlines()
        self.assertEqual(len(calls), 1, calls)
        self.assertIn(f'{self.card}p1 {self.media}', calls[0])

    def test_quick_mount_does_not_count_the_free_space(self):
        self.insert()
        self.fake('df', f'echo df >> {self.log}')
        result = self.sd('mount', 'quick')
        self.assertEqual(result.returncode, 0)
        self.assertIn('SD card on', result.stdout)
        self.assertNotIn('df', self.log.read_text())

    def test_a_card_without_partitions_is_mounted_whole(self):
        self.card.write_text('')
        self.sd('mount')
        self.assertIn(f' {self.card} {self.media}', self.log.read_text())

    def test_eject_unmounts_and_says_so(self):
        self.insert()
        self.sd('mount')
        result = self.sd('eject')
        self.assertEqual(result.returncode, 0)
        self.assertIn('take the SD card out', result.stdout)
        self.assertIn(f'umount {self.media}', self.log.read_text())

    def test_eject_of_a_busy_card_fails(self):
        self.insert()
        self.sd('mount')
        self.fake('umount', 'exit 1')
        result = self.sd('eject')
        self.assertEqual(result.returncode, 1)
        self.assertIn('in use', result.stderr)

    def test_hotplug_works_without_open_descriptors(self):
        self.insert()
        subprocess.run([SH, '-c', f'exec {self.script} block <&- >&- 2>&-'], timeout=30,
                       env={**self.env, 'ACTION': 'add', 'DEVTYPE': 'disk', 'DEVNAME': 'mmcblk0'})
        self.assertIn('mount -t vfat', self.log.read_text())

    def test_hotplug_mounts_and_unmounts_the_card(self):
        self.insert()
        self.sd('block', ACTION='add', DEVTYPE='disk', DEVNAME='mmcblk0')
        self.assertIn(f'mount -t vfat', self.log.read_text())
        self.sd('block', ACTION='remove', DEVTYPE='disk', DEVNAME='mmcblk0')
        self.assertIn(f'umount -l {self.media}', self.log.read_text())

    def test_other_events_do_nothing(self):
        self.insert()
        for args, env in ((['block'], {'DEVTYPE': 'partition', 'DEVNAME': 'mmcblk0p1'}),
                          (['block'], {'DEVTYPE': 'disk', 'DEVNAME': 'loop0'}),
                          (['net'], {'INTERFACE': 'espsta0'})):
            result = self.sd(*args, ACTION='add', **env)
            self.assertEqual((result.returncode, result.stdout, result.stderr), (0, '', ''))
        self.assertEqual(self.log.read_text(), '')


class SdSetupTests(Base):
    """sd setup on a file instead of a card; nothing is mounted."""

    def setUp(self):
        super().setUp()
        self.card = self.dir / 'mmcblk0'
        self.mounts = self.dir / 'mounts'
        self.mounts.write_text('')
        self.size = self.dir / 'size'
        self.home = self.dir / 'flash-home'
        (self.home / '.etc-backup').mkdir(parents=True)
        (self.home / '.etc-backup/shadow').write_text('secret')
        (self.home / 'root').mkdir()
        (self.home / 'root/file').write_text('mine')
        self.new = self.dir / 'new'
        self.flag = self.dir / 'sd-home'
        self.script = self.install('usr/bin/sd', [
            ('/proc/mounts', self.mounts), ('/sys/class/block/mmcblk0/size', self.size),
            ('/dev/mmcblk0', self.card), ('/home/. ', f'{self.home}/. '),
            ('/run/sd-home', self.new), ('/usr/sbin/mke2fs', 'mke2fs'), ('/etc/sd-home', self.flag),
            ('/media', self.dir / 'media'), ('[ -b ', '[ -e '), ('[ ! -b ', '[ ! -e ')])
        self.assertNotIn('cp -a /home', self.script.read_text())
        for name in ('mkdosfs', 'mke2fs', 'mount', 'umount', 'sync'):
            self.fake(name, f'echo "{name} $*" >> {self.log}')
        self.fake('partprobe', f': > {self.card}p1; : > {self.card}p2')

    def setup_card(self, megabytes, answer='YES'):
        with self.card.open('wb') as card:
            card.write(b'old data' * 1000)
            card.truncate(megabytes << 20)
        self.size.write_text(f'{megabytes * 2048}\n')
        return subprocess.run([SH, str(self.script), 'setup'], input=answer + '\n',
                              text=True, capture_output=True, timeout=60, env=self.env)

    def partitions(self):
        mbr = self.card.read_bytes()[:512]
        self.assertEqual(mbr[510:], b'\x55\xaa')
        self.assertEqual(mbr[478:510], bytes(32))
        return [(mbr[i + 4], int.from_bytes(mbr[i + 8:i + 12], 'little'),
                 int.from_bytes(mbr[i + 12:i + 16], 'little')) for i in (446, 462)]

    def test_only_yes_erases(self):
        for answer in ('', 'y', 'yes', 'n'):
            result = self.setup_card(972, answer)
            self.assertEqual(result.returncode, 1)
            self.assertIn('Nothing changed', result.stdout)
            self.assertEqual(self.card.read_bytes()[:8], b'old data')
            self.assertEqual(self.log.read_text(), '')

    def test_partitions_fill_the_card_without_overlap(self):
        for megabytes in (256, 972, 15193, 60000):
            result = self.setup_card(megabytes)
            self.assertEqual(result.returncode, 0, result.stderr)
            (fat, start1, size1), (linux, start2, size2) = self.partitions()
            self.assertEqual((fat, linux, start1), (0x0c, 0x83, 2048))
            self.assertEqual(start1 + size1, start2)
            self.assertEqual(start2 % 2048, 0)
            self.assertEqual(start2 + size2, megabytes * 2048)
            self.assertLessEqual(size1, 4096 * 2048)

    def test_home_is_copied_without_the_secrets(self):
        self.assertEqual(self.setup_card(972).returncode, 0)
        self.assertEqual((self.new / 'root/file').read_text(), 'mine')
        self.assertFalse((self.new / '.etc-backup').exists())
        self.assertTrue((self.home / '.etc-backup/shadow').exists())
        self.assertTrue(self.flag.exists())

    def test_a_failed_copy_leaves_no_marker(self):
        self.fake('cp', 'exit 1')
        result = self.setup_card(972)
        self.assertEqual(result.returncode, 1)
        self.assertFalse((self.new / '.t-linux-home').exists())
        self.assertFalse(self.flag.exists())

    def test_a_tiny_card_is_refused(self):
        result = self.setup_card(128)
        self.assertEqual(result.returncode, 1)
        self.assertIn('too small', result.stderr)
        self.assertEqual(self.card.read_bytes()[:8], b'old data')

    def test_the_card_with_the_running_home_is_safe(self):
        self.mounts.write_text(f'{self.card}p2 /home ext4 rw 0 0\n')
        self.assertEqual(self.setup_card(972).returncode, 1)
        self.assertEqual(self.card.read_bytes()[:8], b'old data')


class StartTests(Base):
    def setUp(self):
        super().setUp()
        self.init = self.dir / 'init.d'
        self.init.mkdir()
        for name in ('tty1', 'console', 'printk'):
            (self.dir / name).write_text('')

    def start(self, **scripts):
        for name, body in scripts.items():
            path = self.init / name
            path.write_text('#!/bin/sh\n' + body + '\n')
            path.chmod(0o755)
        script = self.install('etc/init.d/rcS', [
            ('/etc/init.d/', f'{self.init}/'), ('/run/', f'{self.dir}/'),
            ('/dev/tty1', self.dir / 'tty1'), ('/dev/console', self.dir / 'console'),
            ('[ -c ', '[ -e ')])
        # a file is no tty: opening it again would empty it. The kill is real,
        # it only ever reaches the tee that this script has started.
        script.write_text(script.read_text().replace(
            'J\' > "$SCREEN"', 'J\' >> "$SCREEN"').replace('fakekill ', 'kill '))
        return subprocess.run([SH, str(script)], text=True, capture_output=True,
                              timeout=20, env=self.env)

    def test_messages_go_to_both_and_are_kept(self):
        result = self.start(S01a='echo one $1', S02b='echo two >&2')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, 'one start\ntwo\n')
        self.assertEqual((self.dir / 'boot.log').read_text(), 'one start\ntwo\n')
        self.assertEqual((self.dir / 'tty1').read_text(), 'one start\ntwo\n\033[H\033[J')

    def test_a_service_with_open_output_does_not_hold_up_the_start(self):
        begin = time.monotonic()
        self.start(S01a='sleep 15 &', S02b='echo two')
        self.assertLess(time.monotonic() - begin, 8)
        self.assertIn('two', (self.dir / 'boot.log').read_text())

    def cron(self, stat):
        self.fake('stat', f'printf "{stat}"')
        self.fake('cron-setup', f'echo "setup $*" >> {self.log}')
        self.fake('crond', f'echo crond >> {self.log}')
        self.fake('start-stop-daemon', f'grep -q ^crond {self.log}')
        script = self.install('etc/init.d/S50crond', [
            ('/etc/cron/disabled', self.dir / 'disabled'),
            ('/usr/sbin/cron-setup', 'cron-setup'), ('/usr/sbin/crond', 'crond'),
            ('export SHELL=/bin/sh PATH=/usr/bin:/bin:/usr/sbin:/sbin', '')])
        result = self.run_script(script, 'start')
        self.assertIn('Starting cron: OK', result.stdout, result.stderr)
        return self.calls()

    def test_cron_is_set_up_only_when_something_is_wrong(self):
        self.assertNotIn('setup', self.cron(r'0 711 directory\n0 700 directory\n'))
        self.log.write_text('')
        self.assertIn('setup --prepare', self.cron(r'0 711 directory\n'))
        self.log.write_text('')
        self.assertIn('setup --prepare',
                      self.cron(r'0 711 directory\n0 755 directory\n'))
        self.log.write_text('')
        self.assertIn('setup --prepare',
                      self.cron(r'0 711 symbolic link\n0 700 directory\n'))

    def test_the_network_starts_after_the_services(self):
        names = sorted(p.name for p in (OVERLAY / 'etc/init.d').glob('S*'))
        self.assertEqual(names[-2:], ['S60network', 'S99login'])

    def login(self, mounts=''):
        (self.dir / 'mounts').write_text(mounts)
        script = self.install('etc/init.d/S99login', [
            ('/usr/share/t-linux', OVERLAY / 'usr/share/t-linux'),
            ('/run/', f'{self.dir}/'), ('/etc/bootlog/verbose', self.dir / 'verbose'),
            ('/proc/sys/kernel/printk', self.dir / 'printk'),
            ('/proc/mounts', self.dir / 'mounts')])
        beeps = self.dir / 'beeps'
        beeps.unlink(missing_ok=True)
        self.fake('beep', f'echo "$*" >> {beeps}')
        subprocess.run([SH, str(script), 'start'], check=True, timeout=20, env=self.env)
        for _ in range(50):     # it runs in the background
            if beeps.exists() and beeps.read_text():
                break
            time.sleep(0.02)
        self.assertEqual(beeps.read_text(), 'ready\n')
        return (self.dir / 'issue').read_text(), (self.dir / 'printk').read_text().strip()

    def test_the_picture_fits_the_display(self):
        text, level = self.login('/dev/mmcblk0p2 /home ext4 rw 0 0\n')
        self.assertEqual(level, '4')
        self.assertIn('Home    SD card', text)
        self.assertIn('internal flash', self.login()[0])
        shown = text.replace('\\r', '7.2.4-forkbank').replace('\\\\', '\\')
        self.assertNotIn('%', text)
        # two rows with the 16 colors, as wide as the line below the name
        blocks = [line for line in shown.splitlines() if '\u2588' in line]
        self.assertEqual(len(blocks), 2)
        for line, first in zip(blocks, (30, 90)):
            self.assertEqual(re.findall(r'\x1b\[(\d+)m', line),
                             [str(first + i) for i in range(8)] + ['0'])
        shown = re.sub(r'\x1b\[\d+m', '', shown)
        self.assertEqual({len(line) for line in shown.splitlines() if '\u2588' in line}, {40})
        self.assertTrue(shown.replace('\u2588', '').isascii())
        self.assertLess(max(map(len, shown.splitlines())), 53)
        self.assertLess(len(shown.splitlines()), 21)

    def test_verbose_stays_verbose(self):
        (self.dir / 'verbose').touch()
        self.assertEqual(self.login()[1], '')


class VersionTests(unittest.TestCase):
    """The version is written in four places."""

    def test_version_is_the_same_everywhere(self):
        version = (OVERLAY / 'usr/share/t-linux/version').read_text().strip()
        self.assertRegex(version, r'^\d+\.\d+\.\d+$')
        picture = (OVERLAY / 'usr/share/t-linux/issue').read_text()
        self.assertTrue(picture.splitlines()[0].endswith(f'T-Linux {version}'))
        newest = re.search(r'^## (\d\S*)', (ROOT / 'CHANGELOG.md').read_text(), re.M)
        self.assertEqual(newest[1], version)
        self.assertIn(f'badge/version-{version}-', (ROOT / 'README.md').read_text())


class DisplayTests(Base):
    def setUp(self):
        super().setUp()
        self.sys = self.dir / 'sys'
        for name in ('screen', 'keys', 'fb0'):
            (self.sys / name).mkdir(parents=True)
        self.conf = self.dir / 'display.conf'
        self.tty = self.dir / 'tty1'
        self.line = self.dir / 'line'
        self.fake('start-stop-daemon', f'echo "ssd $*" >> {self.log}')
        self.fake('beep', f'echo "beep $*" >> {self.log}')
        self.fake('gps', f'echo "gps $*" >> {self.log}')
        self.script = self.install('usr/bin/display', [
            ('/sys/class/graphics/fb0/status', self.line),
            ('/etc/display.conf', self.conf), ('/dev/tty1', self.tty),
            ('/sys/class/backlight/fb_st7789v', self.sys / 'screen'),
            ('/sys/class/leds/tdeck::kbd_backlight', self.sys / 'keys'),
            ('/sys/class/graphics/fb0', self.sys / 'fb0')])

    def display(self, *args):
        return subprocess.run([SH, str(self.script), *args], text=True,
                              capture_output=True, timeout=30, env=self.env)

    def state(self):
        return ((self.sys / 'screen/brightness').read_text().strip(),
                (self.sys / 'keys/brightness').read_text().strip(), self.tty.read_text())

    def test_boot_defaults(self):
        self.assertEqual(self.display('apply').returncode, 0)
        self.assertEqual(self.state(), ('16', '40', '\033[9;3]'))
        self.assertFalse(self.conf.exists())

    def test_settings_are_kept(self):
        for args in (('5',), ('keys', 'off'), ('timeout', '10')):
            self.assertEqual(self.display(*args).returncode, 0)
        self.display('apply')
        self.assertEqual(self.state(), ('5', '0', '\033[9;10]'))
        self.assertEqual((self.sys / 'keys/trigger').read_text().strip(), 'backlight')

    def test_the_status_line(self):
        # a file from before there was one
        self.conf.write_text('BRIGHTNESS=9\nKEYLIGHT=40\nTIMEOUT=3\n')
        self.display('apply')
        self.assertIn('ssd -S', self.calls())
        self.assertFalse(self.line.exists())
        self.log.write_text('')
        self.assertEqual(self.display('status', 'off').returncode, 0)
        self.assertIn('ssd -K', self.calls())
        self.assertNotIn('ssd -S', self.calls())
        self.assertEqual(self.line.read_text(), '\n')
        self.assertIn('STATUS=off', self.conf.read_text())
        self.assertIn('BRIGHTNESS=9', self.conf.read_text())
        self.assertIn('status line off', self.display().stdout)

    def test_the_menu_starts_with_the_board_only(self):
        self.display('apply')
        self.assertIn('-x /usr/sbin/tmenu', self.calls())
        self.assertIn('beep apply', self.calls())
        self.assertIn('gps apply', self.calls())
        self.log.write_text('')
        self.assertEqual(self.display('8').returncode, 0)
        self.assertNotIn('tmenu', self.calls())
        self.assertNotIn('beep', self.calls())
        self.assertNotIn('gps', self.calls())

    def test_an_active_trigger_is_not_set_again(self):
        trigger = self.sys / 'keys/trigger'
        trigger.write_text('none [backlight] mmc0\n')
        self.display('apply')
        self.assertEqual(trigger.read_text(), 'none [backlight] mmc0\n')

    def test_nonsense_changes_nothing(self):
        for args in (('0',), ('17',), ('x',), ('keys',), ('keys', '256'), ('timeout', '61'),
                     ('timeout', '-1'), ('timeout', '1; reboot'), ('status',), ('status', 'x')):
            self.assertEqual(self.display(*args).returncode, 2, args)
        self.assertFalse(self.conf.exists())


class BatteryTests(Base):
    def battery(self, **values):
        supply = self.dir / 'supply'
        supply.mkdir(exist_ok=True)
        for name, value in values.items():
            (supply / name).write_text(value + '\n')
        script = self.install('usr/bin/battery', [('/sys/class/power_supply/battery', supply)])
        return subprocess.run([SH, str(script)], text=True, capture_output=True,
                              timeout=30, env=self.env)

    def test_output(self):
        self.assertEqual(self.battery().returncode, 1)
        result = self.battery(voltage_avg='3805000', capacity='56', status='Discharging')
        self.assertEqual(result.stdout, '56%, 3.80 V\n')
        result = self.battery(voltage_avg='4209000', capacity='100', status='Charging')
        self.assertEqual(result.stdout, 'charging, 4.20 V\n')


if __name__ == '__main__':
    unittest.main(verbosity=2)
