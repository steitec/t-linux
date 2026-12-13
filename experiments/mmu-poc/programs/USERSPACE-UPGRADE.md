# Userspace, memory and profiles

## Recovery in the fork backend

`fork/build-kernel-reclaim.sh` applies the base backend, the scheduler adjustment
and `fork/reclaim.patch` to the private build tree. It also applies
`fork/quiet-trace.patch`: the traces of successful forks are off by
default. It produces `out/real-bins/xipImage-fork-quiet` and does not flash.

Each region keeps a circular list of its banks. When one remains:

1. The survivor's content is restored if another bank was resident.
2. It is taken off the list that the context switch walks.
3. Its backing pages are freed. A small descriptor remains until
   the VMA is unmapped, so as not to invalidate references during allocations
   of a fork that may sleep. A later fork creates the pages again.

The exclusion through IRQs is valid **only for the current UP kernel**.
It is not COW, gives no memory protection, does not support multithreaded fork, and the
limit of 512 KiB private per fork remains. Do not change those restrictions
as a side effect of this optimization.

The detection of a shared mm was fixed too: `mm_users` includes temporary
references from `/proc` and ptrace, not only tasks. If there are additional references,
the task list is walked under RCU and other real users
of the same mm are rejected. This keeps measuring a process from causing false fork failures.

New counters:

- `/proc/meminfo`: `ForkShadow` are the backing pages currently allocated,
  including allocations in progress; `ForkRecovered` is the accumulated volume
  of the survivor's backing that was freed, not RAM free at the same time.
- `/proc/PID/status`: `ForkShadow` is the backing of that mm; `PrivateRAM` adds up
  the private regions `VM_MAPPED_COPY` up to `vm_top`. It excludes XIP code,
  kernel memory, administrative structures and shared libraries.

`test-reclaim.py` compiles the real functions with a UP simulator of
allocation and lists: it restores the owner, tests 100 nested cycles,
injects page failures and the exit of a sibling during an allocation.
ASan/UBSan check the host's code; they do not replace the physical tests.
`process-test` additionally checks exit, exec, FD_CLOEXEC, shared offsets,
dup2, failed exec, SIGPIPE/EPIPE, popen, orphans and allocation afterwards.

## The user's shell, separate from the services

`/bin/sh` still points to BusyBox; the boot scripts are not converted
to Bash. `set-user-shell bash` changes **only root** in the persistent `/etc/passwd`
to `/usr/bin/user-shell`, with a backup in `/etc/passwd.before-user-shell`.
passwd is replaced through a temporary file and rename; a lock
directory prevents two simultaneous changes. It changes no passwords or other users.

`user-shell` runs Bash for the user if it exists. In a profile without Bash
it uses BusyBox, so that changing the image does not leave a broken login.
To go back: `set-user-shell sh`. It requires logging in again.

The hush fix keeps the original argv[0] for the login and `$0`,
but removes the `-` prefix **only from the name used for internal NOMMU
re-executions**. That way substitutions/heredocs do not load the profile again.
`hush-login-test.sh` checks a real `-sh` login, a temporary profile loaded
once, nested substitutions and preservation of `$0`.

## Measurements

```sh
programbench -- /bin/bash /usr/share/program-tests/bash-test.sh
programbench -t 20 -- /usr/bin/make -j2
```

The child uses ptrace to stop immediately after `exec`, before
running user code. `PrivateRAM` is measured at that point and then the tracing
is released. The process and `/proc/meminfo` are sampled, asking for intervals
of 10 ms. Reading `/proc` takes time and RAM too.

If the meter owns the terminal in the foreground, it hands it over temporarily
to the child's group and restores it at the end. Without that operation a terminal
ioctl can stop the child with SIGTTOU: it was not a hang of socat.
The terminal of somebody else's job is not taken. The queue, on the other hand, runs
non-interactive jobs; it detects stopped children and ends them with a
diagnostic instead of waiting silently until the timeout.

- `elf_bytes`: size of the executed file; **not** the compressed cost or that
  of its libraries. The links nc/netcat use the complete BusyBox ELF.
- `exec_private_kib`: private regions when the kernel's loader finishes;
  it does not yet include all the initialization of the runtime.
- `sampled_peak_private_kib`, `sampled_own_shadow_kib`: maxima observed in the
  main process. They can miss short peaks; they do not add its descendants.
- `global_shadow_delta_kib`: sampled global maximum minus the initial value;
  it includes descendants and any concurrent service.
- `global_recovered_kib`: global volume freed during the run.
- `launch_ms`: creation of the child, exec and observation of the stop.
- `instrumented_run_ms`: wall time under sampling, not pure CPU time.
- `-1` means value not available, not zero. The exit status is kept.

In the first fork of a region not yet shared, **two** backings are allocated
(parent and child), besides the original and the process's metadata. So
a process with P private KiB can need approximately **2P additional KiB**
for its first fork. In a family already sharing that region
the additional backing of the new child is enough. The `fork-bank` log shows the real P
of each successful fork; do not deduce it from the size of the ELF file.

Since kernel #11 that log is optional, so as not to fill the console or
the dmesg buffer during normal use. For a deliberate measurement:

```sh
echo Y > /sys/module/nommu/parameters/fork_bank_trace
# Run the load to be measured
echo N > /sys/module/nommu/parameters/fork_bank_trace
```

It requires root and returns to N on reboot. It does not change the global printk level,
hides no errors and does not disable `/proc` or the memory recovery.
To enable it from the boot there is `nommu.fork_bank_trace=1` as a
kernel parameter; the normal image does not include it.

### Measured data

[MEASUREMENTS.csv](MEASUREMENTS.csv) records one representative run of
each load on the ESP32, kernel #10, with the light shell during the measurements.
The times are no use for comparing speed between programs: the loads are
different and instrumented. Bash's interactive suite was also tested
separately inside the real login.

| Program | Installed ELF | RAM at exec | Observed private peak | Additional backing of a first fork, up to |
|---|---:|---:|---:|---:|
| Bash | 780,692 B | 140 KiB | 276 KiB | 552 KiB |
| Dash | 94,796 B | 84 KiB | 140 KiB | 280 KiB |
| Make | 195,360 B | 92 KiB | 216 KiB | 432 KiB |
| MicroPython | 311,788 B | 104 KiB | 308 KiB | 616 KiB |
| socat | 242,092 B | 108 KiB | 184 KiB | 304 KiB |

The last column is calculated as 2P from the P observed in the real fork
logs, not from the RAM peak or the sampled reading of ForkShadow.
It excludes process structures and tables. In the interactive login Bash used
344–380 private KiB depending on the state of Readline and the variables of the tests.
The RAM at exec is not that final interactive footprint.

nc uses the same BusyBox ELF, of 846,033 B: there is no second executable
of that size. With `--help`, 40 KiB initially and 76 private KiB were observed,
without fork. TCP/UDP are checked with the network suite, not with the help.

## Job queue

```sh
jobq -j 2 -m 256 -r 512 -w 30 -t 60 -- \
  /usr/bin/make -j1 ::: /bin/bash /home/task.sh
```

`:::` separates commands, without implicit interpretation by a shell. `-j`
limits the workers; `-m` declares the RAM budget per job in KiB;
`-r` leaves a reserve; `-w` limits the wait for admission and `-t` the time of
each job. Up to 64 jobs and 32 workers per call.

Admission looks at MemAvailable, and sets aside the declared reserve and the
budget not yet used by active jobs. It no longer reserves anything for the
copy of itself: it launches with `posix_spawn`, which in this libc falls back to `vfork`
and does not copy the queue's memory, so the job does not cost a fork
bank. If there is not enough, it waits. Real ENOMEM/EAGAIN are retried with a limit.
It reports START/WAIT/EXIT and propagates failures.

`posix_spawn` on NOMMU only works without `file_actions`: as soon as it receives
any, uClibc tries `fork()` and returns `ENOSYS` because there is none
(`librt/spawn.c`). The queue does not need them — the process group and the
default handlers are requested with attributes, and `POSIX_SPAWN_USEVFORK`
keeps those attributes from ruling out the `vfork` path.

It is a cooperative control, **not a guarantee against OOM**: jobs can
exceed their budget, other services can use memory, and NOMMU sometimes needs
contiguous blocks. Jobs must not daemonize or leave
their process group if they want to stay covered by cancellation/timeout.

## Selection and build

```sh
python3 experiments/mmu-poc/programs/image-profiles.py plan --profile bash-network
python3 experiments/mmu-poc/programs/image-profiles.py plan --profile python-automation
python3 experiments/mmu-poc/programs/image-profiles.py plan --programs bash,micropython
python3 experiments/mmu-poc/programs/image-profiles.py build --profile all
# Optional: rebuild the selected programs after showing the estimate
python3 experiments/mmu-poc/programs/image-profiles.py build --profile all --compile
```

It needs the toolchain and the base image of this experiment. `plan` does not compile;
it uses measured costs included in `profile-costs.json`. They are marginal costs of
cramfs XIP: alignment and deduplication make it impossible to promise an exact sum. `build`
checks the real size against **0x780000** and the cramfs integrity, and generates
a JSON with inventory/hash. It refuses to overwrite unless `--replace` is given explicitly.
It does not flash or modify the partitions `/etc` and `/home`.

All profiles keep the original services, BusyBox/nc, libfork,
the MMU tools and the process diagnostics. The selection controls
the **native** MicroPython; the old experimental payload of mmu-run is kept.
They include neither CPython nor Neovim. The programs keep their names and paths.
Make and MicroPython include Dash for their tests and helper scripts;
that dependency also appears when resolving custom selections.

## Size reduction and build decisions

`compare-size.sh` builds Dash and Make with `-Os`, `-Oz`, `-Oz -flto`, without
automatically replacing the installed variant. The builders of
BusyBox and MicroPython accept `OPT_VARIANT`; the physical results decide
what the generator uses, not only the smallest size.

`strip-rootfs.py --section-headers` removes section directories and
offline metadata from a copy. It verifies each program header and **all of its
segment bytes**, allowing only e_shoff/e_shentsize/
e_shnum/e_shstrndx of the ELF header to change. If offsets, permissions, sizes,
code, data, relocations or dynamic tables change, it keeps the original.
The originals for debugging stay in out; fib.elf and timeout.elf are
kept because strip tries to remove an empty PT_LOAD from them.

`test-strip-sections.py` tests the equivalence and that corrupting one byte of
code is detected. The installed executables and libraries have to be
tested on the board again after packaging.

Results of the variants (file size before removing the section
directory; the same functions configured):

| Program | -Os | -Oz | -Oz + LTO | Physical decision |
|---|---:|---:|---:|---|
| Dash | 95,956 B | 95,956 B | 90,924 B | Keep -Os: LTO failed in substitutions with external programs |
| GNU Make | 202,032 B | 202,032 B | 196,464 B | Keep LTO: passed -j2, dependencies, dry-run and errors |
| MicroPython | 312,948 B | 312,948 B | 298,328 B | Keep -Os: LTO produced SIGSEGV at the start |
| BusyBox with nc | 847,192 B | Not measured | 843,288 B | Keep -Os: LTO rejected inittab at boot |

MicroPython with LTO and `-fno-semantic-interposition` gave 298,344 B: it did not improve
the size and was not selected. Bash and socat keep their LTO variants, which
already worked; the suites are repeated after packaging.

## Physical result and final artifacts

Tests of 5 September 2026, ESP32-S3 N16R8 connected over COM.
This complete battery was run with kernel `6.11.0-forkbank #10` and the complete profile.
The later adjustment #11 of the traces keeps that rootfs; see
[UPGRADE.md](../UPGRADE.md#later-console-adjustment) for its hash and tests.
The artifacts and logs in `out/` are local and ignored by Git; they were not published.

| Artifact | Bytes | SHA256 |
|---|---:|---|
| `out/real-bins/xipImage-fork-reclaim` | 3,432,520 | `c74c636a9b3fb1e8e4a2c92782df033863fe928f19022aa926deba351d1ba869` |
| `out/programs/rootfs-upgrade-final.cramfs` | 7,786,496 | `596bc07182e7db0e5610c0a8ecf1b63e3d84f23feef1846043c9abd1f069eab7` |

`rootfs-all.cramfs` and `rootfs-upgrade-reproduced.cramfs` were rebuilt
and compared byte by byte with the installed rootfs. The hash was verified during
flashing. The repository's stable images were not overwritten.

| Selection built | Rootfs | Free in the partition |
|---|---:|---:|
| all | 7,786,496 B | 77,824 B |
| bash-network | 7,487,488 B | 376,832 B |
| python-automation | 6,750,208 B | 1,114,112 B |
| custom: bash,micropython (includes Dash) | 7,348,224 B | 516,096 B |

`rootfs-python-final.cramfs`, without Bash, was flashed as well: the persistent login
used BusyBox correctly, and MicroPython and Make passed. The complete
profile was then restored. That trial precedes the last terminal adjustment of the
measuring tools; the canonical profiles were rebuilt afterwards
with that adjustment and checked on the host. It is not claimed that every
custom combination has booted on the board.

Results of the final log `out/programs/board-upgrade-final.log`:

- `process-test` 10/10, plus three complete repetitions. Each run
  includes 24 repeated forks and its own backing returning to zero.
- Measured recovery of the parent: **0 → 124 → 0 KiB**. Exec also frees
  its backing while the child stays alive with a new image.
- Interactive Bash: arrays, associative arrays, regex, independent subshell,
  pipelines, PIPESTATUS, process substitution, mapfile, wait and signals.
- Hush login: profile loaded once, 20 nested substitutions, `$0` and heredoc.
- Dash, Make LTO (`-j2`, dependencies, no-op, dry-run, expected error),
  native MicroPython (including five real forks and IPC), and network with socat/nc
  (TCP, UDP and Unix sockets): complete suites passed.
- Queue: concurrency limit, waiting for budget, failed exec,
  timeout and detection of a child stopped with SIGSTOP.
- Static fork 5/5, dynamic 5/5 and atfork callbacks passed.
- MMU A/B/A/B: 103/1006/106/1012, alias deactivated; Fibonacci(20)=6765.
- socat with output to the terminal under programbench ended with code 0;
  the terminal was restored. Wi-Fi scan: five networks detected.

Snapshot at the end: MemFree 1356 KiB, MemAvailable 1292 KiB,
ForkShadow 0 KiB, ForkRecovered 45176 KiB accumulated. The last value counts
memory recovered over many forks, **not** available physical RAM.
Taint 0, no BUG, WARNING, OOM, page allocation failures or panic in
the log of this battery. It does not amount to a test of unlimited duration.

Additional local evidence:

- `out/programs/board-benchmark-fixed.log`: measured loads of the CSV.
- `out/programs/board-profile-python.log`: boot without Bash and suites.
- `out/programs/flash-upgrade-final.log`: writing/verification of the final rootfs.
- `out/flash-kernel-proc-users.log`: writing/verification of kernel #10.
- Host: test-reclaim with ASan/UBSan, test-process-tools (including ptrace),
  PTY test of the meter, test-strip-sections, test-profiles and test-serial.
