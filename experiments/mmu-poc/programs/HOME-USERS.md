# Web, users and sessions

Without sudo or doas, by decision of the user. Bash is still the user's
shell; `/bin/sh` is still BusyBox for the services. The kernel is not
modified and no additional hardware is needed.

## Web and persistent data

The server looks for `/home/www/index.html` and `/home/www/cgi-bin/`. There is no
`/www` in the rootfs any more. The initial files are kept compressed in
`/usr/share/esp32-home/www.tar.gz` to seed a new home partition:
they are not served from that file, and user changes are not overwritten at boot.

```sh
nano /home/www/index.html
web-server on
web-server status
web-server off
```

HTTP runs as `www-data`, not root. The original HTML and CGI do not change.
A new CGI must be executable and able to read its dependencies as www-data.
Do not grant general write access to the content or put secrets there.
No HTTP authentication or remote administration API is added.

`home-init` seeds only missing files on `/home`, JFFS2 mounted
for writing. `S06home-users` runs it during the boot. After updating
only the rootfs of an existing installation, run as root:

```sh
home-users-setup
```

The initial installation decompresses with `gzip -dc` and extracts with `tar -xf`:
the selected BusyBox does not support `tar -z`. A damaged gzip aborts the seeding
and removes its temporary directory; the next boot can try again.

It installs the hook and the initial profile without replacing existing accounts, passwords,
customized web or files. The migration keeps the enabled/disabled
state of HTTP and rejects customized services on port 80.
The initial README of `/home/root` starts with
`Hi, Welcome to Linux on esp32-S3 !!!`.

## Users and permissions

```sh
adduser -s /usr/bin/user-shell alice
su - alice
passwd
exit
```

`adduser` asks for a password and creates `/home/alice`, owned by the user,
with mode 0700. Its initial profile sets umask 077. `passwd` changes
passwords; `su -` asks for root's password from another user.
`addgroup alice GROUP`, `delgroup alice GROUP`, `groups alice` manage groups.
There is no automatic elevation from belonging to wheel: **sudo/doas are not there**.

BusyBox is root:root 4755 in the image. Its applet table drops privileges
in ordinary tools and lets su/passwd apply their checks.
The bit is set after modifying the ELFs: strip can remove it.
Do not make shells or dtach SUID.

Unix permissions work, but this NOMMU kernel **has no hardware
memory isolation**. The accounts do not turn the board into a safe
environment for running hostile code or giving access to untrusted users.

## Sessions and jobs

```sh
session work
# Ctrl-] detaches from the session without ending its shell.
session list
session work
# exit inside the session ends its shell.
```

`session` uses original dtach 0.9, with sockets in `/tmp/dtach-UID` (0700).
Each session is independent. It is not tmux: it adds no panes or persistent
visual history. To create one without attaching: `session start name COMMAND`.
Names may contain letters, digits, hyphen and underscore.

The sessions use Dash by default (BusyBox sh if it is not installed), to
leave RAM for attaching clients and launching programs. The main login stays
on Bash. Explicit Bash: `session work /bin/bash -l`. One main console
plus two additional Bash exhausted the RAM when attaching the second client;
that combination is not recommended. No artificial process limit is imposed.

During the tests of the diagnostic image the RAM was also exhausted when launching `id` with
two interactive Bash, and when running `session list` from Bash with two
Dash sessions open. For the test of several sessions the main
console is switched temporarily with `exec /usr/bin/dash -i`; at the end
Bash is brought back with `exec /bin/bash -l`. The `nohup` test is run
separately, without the two sessions. These are measured concurrency limits, not a
promise that any program can run inside those sessions.

For a process that needs no terminal:

```sh
nohup micropython /home/root/task.py > /home/root/task.log 2>&1 < /dev/null &
```

`&` only sends it to the background; nohup keeps SIGHUP from ending it and the
redirections make it independent of the terminal. It survives closing COM if
the board stays powered and the console program does not reset it with DTR/RTS.
Neither dtach nor nohup survives reboots or a loss of power.
Each shell/process uses RAM; the number of sessions is not unlimited.

On this Linux PC the included console was verified, which opens DTR/RTS together
to avoid the reset pulse produced by changing them separately
(`python` is one with pySerial, such as the one esptool is installed with):

```sh
python experiments/mmu-poc/serial-probe.py \
  /dev/serial/by-id/usb-1a86_USB_Single_Serial_5B8E071013-if00 --terminal
```

Press Enter to see the prompt. Ctrl-] is sent to dtach; Ctrl-X closes the
console on the PC. It does not log in automatically or record passwords.
On another machine use Python with pySerial 3.x and the corresponding port.
The atomic opening is POSIX; the same behaviour is not promised on Windows
or with another program that changes the reset lines. The implementation uses
two internal pySerial hooks, covered by a local test: review them when updating it.
pySerial documents this risk of pulses when opening the port in its
[open() API](https://pyserial.readthedocs.io/en/latest/pyserial_api.html#serial.Serial.open).

## Build and tests

dtach: commit `b027c27b2439081064d07a86883c8e0b20a183c9` of
<https://github.com/crigler/dtach>. Save the codeload archive of that commit
as `out/programs/dtach-b027c27.tar.gz`; `build-dtach.sh` validates its SHA256.
It uses the portable PTY implementation and libfork; it does not replace libc.

```sh
bash experiments/mmu-poc/programs/build-netcat.sh
bash experiments/mmu-poc/programs/build-dtach.sh
python3 experiments/mmu-poc/programs/image-profiles.py build --profile all \
  --output experiments/mmu-poc/out/programs/rootfs-home-users-ready.cramfs
python3 experiments/mmu-poc/programs/test-home-users.py
```

The experimental profiles include dtach. The normal defconfig includes
the migration of web and users; building that defconfig alone does not yet include
the experimental port of dtach/libfork. Do not confuse the two pipelines.

`test-home-users-board.py PORT` is an explicit physical test: it creates and removes
the users `hwchecka/b`, verifies passwords without recording them, tests local HTTP,
two sessions and closing/reopening COM. It rejects users that already exist.
Do not run it at the same time as screen or another console. It does not flash.

Flashing is limited to the rootfs at `0x540000`; `/etc` and `/home` are kept.
The JSON manifest next to the image holds size, free space and SHA256.

## Physical state verified on 2026-09-05

`rootfs-home-users-ready.cramfs` flashed: 7,811,072 bytes, 53,248 free
(52 KiB), SHA256
`e20728040823087bc694818dc2e82e633af4cb785324c297dcd928e576fd5b0e`.
Esptool verified the written hash. Nothing was repartitioned, and /etc,
/home and the kernel were not flashed. There is no sudo or doas in the image.

Checked on the board:

- Correct README, no /www and the original web content intact.
- Two temporary users with their own UID and home, mode 0700; access denied
  to shadow, root's README and the other's home; writing in their own home.
- Adding/removing group membership; su from an unprivileged user
  accepts the correct password and rejects a wrong one.
- HTML over HTTP identical to the local file; CGI returns JSON; www-data
  can read the web but neither write it nor read shadow. HTTP was left off,
  as it was before the tests.
- A dtach job of an ordinary user finishes and writes to its own home.
- Two simultaneous Dash sessions are created, attached and detached with Ctrl-].
- A Bash session was created, attached and ran builtins in an earlier test.
  Two additional Bash exhausted the RAM when attaching the second client.

The initial test confirmed a reset: the boot_id changed when COM was reopened.
The helper on the PC was fixed to apply DTR/RTS with a single TIOCMSET
and to disable HUPCL. With that opening the complete suite finished correctly:
same boot_id, two sessions with independent variables kept after
reconnecting, clean exit of both, and an additional Bash session with the correct id.
The syntax error `&;` was in the test and was fixed too.

An additional test closed and reopened COM three times, checking at each
step the boot_id and the live PID of a nohup job. The job waited for a
signal through a file: it was allowed to end only after the three reconnections.
This checks that it had not ended before the port was closed.

Physical regressions of the installed image: process-test 10/10, recovery
of the parent's backing 0 → 124 → 0 KiB, Bash, Dash, MicroPython with forks and IPC,
GNU Make -j2, socat/nc over TCP/UDP/Unix socket, hush login and mmu-run A/B/A/B
(103/1006/106/1012) and Fibonacci(20)=6765: passed. The scripts for Make/network/login
run with Dash, as their shebangs say; BusyBox sh does not support all
the options those tests use.

Jobq passed concurrency limited to two, rejection by memory budget,
failed exec and timeout. The `--terminal` mode was tested physically: create a
session, store a variable, Ctrl-], Ctrl-X, open another console and attach
again; the variable was kept. `exit` ended the session and COM was released.

Finally `sync; reboot` was run on purpose: seven persistent files
(Sudoku, README, HTML, CGI, passwd, shadow and inetd.conf) kept their hashes.
Root's home stayed at 0700, BusyBox at 4755, HTTP off, taint 0 and
process-test passed 10/10 again after the boot. The test sessions
were ended; no program is configured to start hidden.

Last reading: no users hwchecka/b or test sessions are left,
`tainted=0`. `/home/root/sudoku.py` keeps SHA256
`7864439fb085fae1e2c09e38b9f666b2672b56f795947659cdfc6a0113c9173f`.
Final logs in `out/programs/home-users-atomic-com.log`,
`com-reconnect-three.log`, `home-users-regressions.log` and
`home-reboot-final.log`, together with `flash-home-users-ready.log`.
The earlier logs keep the failures
of the development and must not be confused with the final validation.
