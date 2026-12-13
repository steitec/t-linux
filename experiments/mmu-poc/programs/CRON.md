# Scheduled tasks

Cron of BusyBox 1.36.1: `/usr/sbin/crond` and `/usr/bin/crontab`, without an
additional mail daemon. SQLite was cancelled by the user: it is neither included nor
installed. No sudo or doas is added and no partitions are changed.

## Use

```sh
crontab -e
crontab -l
cron-server status
```

In the editor (nano by default) each line has five fields and a command:

```cron
# minute hour day-of-month month day-of-week command
*/5 * * * * /usr/bin/micropython /home/root/task.py >> /home/root/task.log 2>&1
@reboot /bin/echo Boot >> /home/root/boots.log
```

The file task.py of the example must exist; no task is installed
by default. `crontab -r` deletes **all tasks of the current user**.
Root can manage another account with `crontab -u alice -e`.
Each user can list, edit and install only their own table.

```sh
cron-server off  # stops it, and disables it for later boots too
cron-server on   # enables it now and for later boots
```

The service uses `/bin/sh` by default to save RAM; the login stays on
Bash. A table can declare `SHELL=/bin/bash`, but that costs more memory.
`HOME` and the credentials are those of the table's owner. The default
PATH is `/usr/bin:/bin:/usr/sbin:/sbin`; `PATH=...` can be declared.
It is better to use absolute paths and to redirect stdout/stderr to a file:
no mail is sent. `tail /var/log/messages` shows events of the daemon.

The tables live in `/etc/cron/crontabs` on the persistent partition of
/etc, not in /tmp. `@reboot` runs when the daemon starts for the first time
in a boot of the system, not every time it is restarted by hand.
The tasks survive closing COM if the console does not cause a reset.

Cron works with the date/time of **the board**, not of the PC. Check `date`:
without an additional RTC a boot can start in 1970 until the time is synchronized
over the network or set by hand. Real times/calendars need a
correct clock; recovering runs missed while it was
off is not promised. The resolution is one minute, not seconds. It is not systemd timers.

As long as the table is not reloaded, BusyBox does not start another instance of the
same line while its job is still alive. Different lines can coincide: plan the RAM
or use `jobq` to limit the concurrency within a job.

## Integration

`cron-setup` prepares the directories and installs the missing hook S50crond in
existing installations; it replaces neither tables nor a customized hook.
In new images the overlay already contains the hook. The initial state is
enabled, without tasks. The directory `/etc/cron` is root 0711 so that the
unprivileged editor can reach its own temporary file; `/etc/cron/crontabs` is root 0700
and the tables are root 0600. SUID BusyBox checks the requesting user.

The service is identified by PID and name when it is stopped; the name
of the BusyBox link is not used as if it were an independent process. The launch
sets a basic environment and waits for the PID before announcing that it started.
FEATURE_PIDFILE is enabled with the directory /var/run: the PID and the marker
of @reboot must be in writable RAM, not in the cramfs root.
It does not convert the services to Bash.

FEATURE_CROND_D is enabled too: BusyBox 1.36.1 makes the copy of the line that
the parser of @reboot and other special times needs depend on that
option. Without it, @reboot ended the daemon when the table was read. Enabling
the option does not switch on debug logging of the service: it starts with -l 8.

The environment per job in crond is fixed: PATH has its own pointer in
the NOMMU/putenv path, separate from SHELL; when a table does not specify
PATH the default is restored, without inheriting that of another table.

## Build

```sh
bash experiments/mmu-poc/programs/build-netcat.sh
python3 experiments/mmu-poc/programs/image-profiles.py build --profile all \
  --output experiments/mmu-poc/out/programs/rootfs-cron-special-ready.cramfs
python3 experiments/mmu-poc/programs/test-cron-image.py \
  experiments/mmu-poc/out/programs/rootfs-cron-special-ready.cramfs
```

The complete image measures 7,819,264 bytes; 45,056 bytes (44 KiB) are left.
That is 8,192 bytes more than the image with users/sessions.
SHA256: `a2fbccd878a2e9228d49c866c44889f5fb6d052e88fc5039feed960f82bb6e99`.
Only the rootfs is written at 0x540000. Kernel, /etc and /home are kept.

`test-cron-board.py PORT` creates two temporary users, installs tasks,
waits for their real minute, checks UID/HOME/PATH/SHELL, permissions, editing,
on/off and reboots to verify persistence and @reboot. It removes
its tables and users at the end. It does not alter the clock to speed up tests.

## Tests on the board (2026-09-05)

With the image identified above and the existing kernel `6.11.0-forkbank #11`:

- Two tables ran jobs at a real minute boundary, with correct and separate UID,
  file owner, HOME, SHELL and PATH.
- Users without root could list, install and edit their table; they could not
  read that of the other user or manage root's.
- `cron-server off/on` stopped and started the daemon. After a real reboot
  the tables persisted and @reboot ran as its owner.
- Kernel without taint and SQLite absent. The temporary accounts, homes and tables
  of the tests were removed; no example task was left installed.
- With cron active, processes 10/10, Bash, MicroPython (five
  forks with independent heap), hush login, Dash and socat/nc over TCP, UDP and
  local Unix sockets passed too. Log: `out/programs/cron-final-regressions.log`.

Local log: `out/programs/cron-special-functional.log`. The image test
also checks the configuration requirements that caused the initial
failures (PID in RAM and the copy of the line for special times).
