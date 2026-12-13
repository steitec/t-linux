# Bash, netcat and socat

History of the first integration. For the current configuration, see
[userspace, memory and profiles](USERSPACE-UPGRADE.md): separate user Bash,
fixed BusyBox and recovery of the backing in the kernel.

Local build for Xtensa CALL0 FDPIC and `6.11.0-forkbank #7`.
It does not enable CONFIG_MMU or turn the experimental backend into a universal fork.

## Components

- Bash 5.2.37, `/bin/bash`: linked with libfork and the ncurses already installed.
  Built-in Readline, history, arrays, regex, jobs and process substitution.
  It uses libc's malloc, LTO and size optimization. The complete help of the
  builtins lives in `/usr/share/bash/helpfiles`, compressed by cramfs, and is still
  available through `help`. No translations or builtin extensions
  through `enable -f`; this avoids exporting all of Bash/Readline for that function.
  It does not disable scripts or running external programs.
- BusyBox 1.36.1: keeps its configuration and adds only NC, NETCAT,
  NC_SERVER, NC_EXTRA and NC_110_COMPAT. `/bin/nc` and `/bin/netcat` are links
  to BusyBox, with TCP, UDP, listening and timeout. No other copy of nc is installed.
- Socat 1.8.1.3, `/usr/bin/socat`: libfork, TCP/UDP, Unix sockets, EXEC,
  SYSTEM, PTY, pipes and files. Without OpenSSL, Readline, syscall tracing
  or the filan analyzer; messages from NOTICE to FATAL. SCTP, DCCP,
  VSOCK, namespaces and POSIX queues are left out because the kernel does not enable them.
- GNU Make 4.4.1 and MicroPython 1.26.0 are kept without replacing them.

The limits of the backend still apply: 512 KiB private per bank,
no multithreaded fork and no copy-on-write. The compatibility of a program
is confirmed with physical tests, not merely by the fact that it links.

## Reproduction

```sh
bash experiments/mmu-poc/programs/fetch-shell-tools.sh
bash experiments/mmu-poc/programs/build-bash.sh
bash experiments/mmu-poc/programs/build-netcat.sh
bash experiments/mmu-poc/programs/build-socat.sh
bash experiments/mmu-poc/programs/make-shell-tools-image.sh
```

Sources and hashes: [Bash in Buildroot](https://raw.githubusercontent.com/buildroot/buildroot/master/package/bash/bash.hash)
and [socat in Buildroot](https://raw.githubusercontent.com/buildroot/buildroot/master/package/socat/socat.hash).
The versions and SHA-256 are pinned in `shell-tools.sha256`; TLS
validation is not disabled. BusyBox is built in a copy of the original tree
already patched by Buildroot, without modifying that tree or its configuration.

The initial phase leaves `/bin/sh` and the persistent `/etc/passwd` unchanged.
The packager does not flash, validates the cramfs and rejects images that exceed
0x780000 bytes. It does not touch stable images, kernel, `/etc` or `/home`.

## Sizes and local checks

First image without additional optimizations: 8142848 bytes, rejected
for exceeding the partition by 272 KiB. The selected image measures
**7860224 bytes**, with **4096 bytes free**. That is very little margin for
adding more programs; the partition must not be enlarged without planning
the backup and the distribution of persistent data.

SHA-256 of `rootfs-shell-tools.cramfs`:
First version: `1633b184fb5aa3ef8b4e07a581f4b21620782162bea76606d50a8a5a4ad8c9c1`.
With the PID cache on demand:
`13a96d662b6cfc2b6ad13fba491db4a716848692b16f97c45b58aadc71b13733`.

SHA-256 of the executables:

- Initial Bash, before the cache adjustment:
  `abe8157efd57a58eef2ee1b060bb2af0e15c25fc942606660c8ab4e3cbbc0bce`.
- Fixed Bash: `251387b427c5429eaed6fc6aa38c5abb0819416b8670f0b3d77c7b8e80a74598`.
- Socat: `96df94995b417aa17152f4c396b859bb05925d92ae54266abcab3fc6bddcb79d`.
- BusyBox: `d1fb4852ec83f146d3ff67de4082095058c128db63a669d1c4bfd93dce822925`.

`bash-test.sh` passes in the host's Bash; that does not count as validation of the board.
`network-tools-test.sh` limits all IP listeners to loopback and checks
file transfer, TCP with three clients, UDP and Unix sockets.

## First physical test and allocation of process states

`board-shell-tools.log`: the three binaries start. Socat and nc pass
file transfer, TCP with three clients (fork + EXEC), UDP and Unix.
Atfork, complete MicroPython and MMU A/B/A/B still work.

Bash passes arrays, regex, isolation, pipelines and PIPESTATUS, but the combined
suite fails while trying to allocate 524288 bytes. The kernel reports that there
is no sufficient contiguous block; that log must not be described as clean.
Process substitution and read/mapfile on their own do pass.

`jobs.c:bgp_resize` allocates in advance up to MAX_CHILD_MAX entries
of 16 bytes (32768 * 16 = 512 KiB) when storing the states of ended processes.
`bash-pid-cache.patch` starts with the original 512 entries (8 KiB) and
doubles the capacity only when it fills up. It keeps the limit and the indices;
it does not reduce the maximum number of processes or fake results of wait.
`test-bash-pid-cache.py` compiles the real patched function in a fixture with
ASan/UBSan: initial allocation, growth, keeping 32768 states
and wrapping around to the start without an additional allocation pass. LeakSanitizer is
disabled because the sandbox uses ptrace; ASan/UBSan stay enabled.

## Physical test after fixing the cache

`board-shell-tools-pid-cache.log`: Bash passes two consecutive complete suites,
including the sequence that failed. Interactive mode with Readline (`bind`),
separate help (`help printf`) and history pass. Loading `/etc/profile` in
POSIX mode and running `$(id -u)` without the recursion of the BusyBox login pass.

Network (TCP, UDP, Unix, fork+exec), Make -j2, complete MicroPython,
both fork suites (5/5 each) and atfork pass again. Tainted=0, no WARNING/BUG/OOM,
panic or allocation failures in dmesg. 1708 KiB of RAM free, 1600 KiB available
before the profile test. Kernel unchanged.

To prepare the boot test with Bash as sh:

```sh
bash experiments/mmu-poc/programs/make-shell-tools-image.sh --bash-as-sh
```

It produces `rootfs-bash-sh.cramfs` without overwriting `rootfs-shell-tools.cramfs`.
Only the link `/bin/sh` changes, from BusyBox to Bash. The persistent passwd
does not change: invoked as `sh`, Bash uses POSIX mode; `bash` keeps
its normal mode. `/bin/busybox sh` is still available as a recovery shell.
Size 7860224 bytes, SHA-256
`934058fca9fec83e8bb8bdb8762d7caf422d3b8abb659f13493a5b268bdf7473`.

## Global replacement of sh: rejected in the physical test

`board-bash-sh.log` confirms the login with `$0=-sh`, Bash 5.2.37 and `/bin/sh -> bash`.
It also records a real failure to allocate 64 KiB in `default.script`
(DHCP) when running the services and the login with Bash. The interactive shell
has 376832 private bytes per bank; after the first commands
968 KiB of RAM are free and 744 KiB available, against 1708/1600 KiB in phase A.
Because of that regression it is not accepted as the default configuration.

`rootfs-shell-tools.cramfs` is selected again (fixed Bash, socat and nc,
but `/bin/sh -> busybox`). The option `--bash-as-sh` is kept only
to reproduce the experiment; do not use it as a stable image.
The persistent data and the kernel were not changed.

The COM reader was adapted to Readline's CSI sequences: before, it could report
a timeout although Bash had run the command correctly. `test-serial.py`
checks that both BusyBox and Bash are recognized and that the echo of the command
is not confused with its result. This problem of the reader is independent
of the confirmed memory failure in DHCP.

## Final installed state

`rootfs-shell-tools.cramfs` restored and verified by esptool, SHA-256
`13a96d662b6cfc2b6ad13fba491db4a716848692b16f97c45b58aadc71b13733`.
Log: `flash-shell-tools-final.log`; console: `board-shell-tools-final.log`.

`/bin/sh -> busybox` and the real paths of Bash, socat, nc and
netcat checked. Complete Bash, TCP/UDP/Unix network with fork+exec,
complete MicroPython, Make -j2 and MMU A/B/A/B pass again. The three hashes of the
executables match the host. A Wi-Fi scan returns 5 networks. Tainted=0, no
WARNING/BUG/OOM/panic or allocation failures recorded. 1668 KiB of RAM
free and 1564 KiB available after the tests. COM port closed.

To enter Bash run `bash`, and return with `exit`.
Neither the persistent login shell nor the interpreter of the services has been changed.
