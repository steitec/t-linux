# Native programs: results of 2026-09-05

To build the complete system from clean sources, see
[the integrated run](../../../build/README.md). The commands and hashes
of this document describe the earlier incremental builds.

Later update: [userspace, memory and profiles](USERSPACE-UPGRADE.md).
Editable web, users and sessions: [use and verification](HOME-USERS.md).
That document describes the new kernel, Bash only for the user and the current
image. The results and hashes below are kept as history.

Scheduled tasks: [cron](CRON.md), with the most recent image and tests.

Local work on `mmu-poc`, no push. Physical kernel `6.11.0-forkbank #7`.
These programs use Linux FDPIC and the kernel's fork backend, not the
freestanding ELF loader of `mmu-run`.

## Current selection

- `/usr/bin/dash` 0.5.12 and `/usr/bin/make` 4.4.1, without experimental suffixes.
  `/bin/sh` is still BusyBox. The suites use the real names.
- Bash 5.2.37, socat 1.8.1.3 and BusyBox's nc/netcat are integrated in
  `rootfs-shell-tools.cramfs`. See [build and tests](SHELL-TOOLS.md).
  Bash works as `/bin/bash`; replacing `/bin/sh` globally caused
  RAM pressure and a failure in DHCP, so BusyBox is kept for sh.
- `/usr/bin/micropython`: Unix port of MicroPython 1.26.0, 128 KiB of GC
  split into four heaps, libc setjmp for the FDPIC ABI.
  It is not CPython and is not installed under the name `python`.
- CPython 3.12.5: compiled and measured, but **discarded by the user**.
  It was never flashed. Do not continue it or include it in the normal images.
- Neovim 0.11.4: **experiment stopped by decision of the user**.
  Do not include it in the normal image. The real code of the editor was compiled
  with PUC Lua 5.1, without JIT and without the complete runtime; the executable had
  5.18 MiB of code/constants and about 293 KiB of data/BSS. The temporary
  image required leaving out services. It never worked on the board:
  `nvim --version` and headless execution aborted with SIGABRT.

## MicroPython: physical tests

`out/programs/board-programs.log` records:

- Big integers, double, struct; JSON, regex and SHA256.
- Writing/reading in `/tmp`, import of a `.py` module from that directory.
- Exceptions, generators and 100 allocation/collection cycles.
- UDP over loopback. The Unix port expects a binary sockaddr obtained with
  `getaddrinfo`, not a CPython-style tuple. The initial test was fixed.
- Five forks per suite: independent Python heap, pipes, waitpid and exit 7.
- Launching Dash with a pipeline through `os.system`.
- First complete suite: 1.56 s; three additional complete repetitions.
- The kernel reported 307200 private bytes per MicroPython fork.
- Dash: complete suite in 2.04 s; Make `-j2`: 2.70 s.
- Static and dynamic fork tests: 5/5 each; `execlp` fixed so
  that the self-test also works when invoked through PATH.
- `tainted=0`; after repetitions, 1812 KiB of RAM free, 1668 KiB available.

The `posix` extension is our own: fork, waitpid, pipe, read/write, close,
_exit. `read` has an explicit limit of 4096 bytes per call.
General compatibility with CPython modules, pip, SSL or threads is not promised.

## Reusable result of the Neovim attempt

The NOMMU uClibc returns EPERM when registering atfork. Libuv demands that
operation. `fork-compat.c` now keeps up to 32 registrations and runs:

1. prepare in reverse order;
2. a real clone without CLONE_VM;
3. parent or child in registration order; also parent if clone fails.

Order, independence and the registration limit were tested on the host and on the ESP32
(`board-neovim-atfork.log`). A failed clone and preservation
of errno were also tested through a syscall wrapper on the host. **This was not enough
to start Neovim**: the abort persisted and its diagnosis was not finished.

It does not enable multithreaded fork: the kernel still rejects it. Nor does it offer
general repair of inherited locks or unloading of DSOs with callbacks.

libuv 1.50.0, Lua 5.1.5, Luv 1.50.0-1, LPeg 1.1.0,
Tree-sitter 0.25.6, Unibilium 2.1.2, utf8proc 2.10.0 and libiconv 1.17 were compiled.
getifaddrs and libutil were prepared from uClibc 1.0.48 separately,
without replacing the system's libc. **These dependencies are not completely
validated on hardware.** `uv-test.c` is compiled, not run.

Scripts, patches, sources and experimental images are kept to
reproduce the work; the repository's stable images were not deleted.

## Building the selected image

```sh
bash experiments/mmu-poc/fork/build-test.sh
bash experiments/mmu-poc/programs/build-atfork-test.sh
bash experiments/mmu-poc/programs/build-micropython.sh
bash experiments/mmu-poc/programs/make-image.sh
```

It needs the binaries `out/real-bins/dash` and `make` from `fork/real/build.sh`.
It produces `out/programs/rootfs-programs.cramfs`; it checks size and cramfs.
The build scripts do not flash. Neovim/CPython stay excluded.

## Which program copies memory when launching another

On NOMMU `fork()` is implemented by the kernel's bank backend: it copies the
private memory of the process. `vfork()` copies nothing — it shares the memory and
suspends the parent until the `exec`. A program that only launches another and calls
`exec` right away does not need that copy, and each one moved to `vfork` lowers
the RAM peak of the whole image.

| program | launches with | why |
|---|---|---|
| BusyBox, wpa_supplicant, udhcpc, crond | `vfork` | they already did on NOMMU |
| make | `vfork` | only launches recipes; see [fork/real](../fork/real/README.md) |
| jobq | `posix_spawn`, which falls back to `vfork` here | launches and calls `exec`, with nothing in between |
| dtach, the shell of the session | `vfork` | `dtach-vfork.patch` |
| dtach, the master that daemonizes | `fork` | that child never calls `exec` |
| dash, bash | `vfork` for simple external commands, `fork` for the rest | pipelines, `$(...)`, subshells and `&` need separate memory |
| socat | `fork` | see below |
| programbench, process-test | `fork` | they are the tools that measure it |

`posix_spawn` in this libc only reaches `vfork` if it gets no
`file_actions`: as soon as it receives any it tries `fork()` and returns `ENOSYS`,
because there is none on NOMMU (`librt/spawn.c:123`). Attributes do work,
with `POSIX_SPAWN_USEVFORK` so that asking for a process group or default
handlers does not rule out the `vfork` path. The `execvp()` of this uClibc is
written for that case: on NOMMU it allocates with a cached `mmap` instead of `malloc`,
precisely to leave no garbage in the suspended parent (`libc/unistd/exec.c`).

### socat stays on fork

Socat has a single `xio_fork()` and twelve places that call it. Eleven are the mode
of one process per connection (`xio-listen.c`, `xio-socket.c` ×2, `xio-udp.c`,
`xio-socks.c`, `xio-socks5.c`, `xio-proxy.c`, `xio-unix.c`, `xio-ipapp.c`,
`xio-openssl.c`, `xio-posixmq.c`): the child keeps running the transfer
loop and **never calls `exec`**. There `vfork` is impossible by definition.
The twelfth, `xio-progcall.c:412`, is `EXEC:`/`SYSTEM:` and does end in `exec`,
but `xio_fork()` returns 0 to its caller — something a `vfork` child cannot
do, because it runs on the parent's stack — and before that it writes global
state (`num_child`, `diedunknown[]`, `xiodroplocks()`, `diag_fork()`,
`xiosetenvulong("PID")`) which under `vfork` would land in the memory of the suspended
parent. Converting it means rewriting `xio_fork` and its twelve calls: a socat of
our own, not a patch. It stays as it is.

## Reducing ELF metadata

`make-image.sh` now applies `strip-rootfs.py` to a copy of the files,
before generating the cramfs. It uses Xtensa's strip with `--strip-unneeded` and
removes `.xt.prop` / `.xt.lit` not allocated in memory. These are not the code
sections or the literals used during execution. The allocated
sections, dynamic symbols, relocations and FDPIC fixups are kept.
The check compares the allocated sections and the program
headers byte by byte, including XIP offsets, permissions and stack size. If they changed,
the original file is kept: that happens with `fib.elf` and `timeout.elf`, where
strip would try to remove an empty PT_LOAD segment.

To reduce an existing image without rebuilding or overwriting it:

```sh
bash experiments/mmu-poc/programs/compact-image.sh
```

Result: `out/programs/rootfs-programs-stripped.cramfs`, **6836224 bytes**,
against 7819264 originally. **983040 bytes (960 KiB)** are recovered, leaving
**1028096 bytes (1004 KiB)** free in the partition of 0x780000 bytes.
SHA256: `adbae72646ce9048999bd2e9f26a8ab50d72e13f510b7a23459ebb28667acde6`.
The complete rebuild with `make-image.sh` produced exactly that hash.

Local verification: the same 657 paths, modes and link targets; 143 ELFs
changed, keeping their execution information, and all the files that are
not ELF stayed identical. A second pass removed 0 bytes.
The previous image and the build binaries are kept for debugging;
only the installed copy loses analysis/debug metadata.

**Verified on the board:** flashed over COM at 0x540000 with a hash
check (`out/programs/flash-stripped.log`). Kernel and data partitions
unchanged. In `board-stripped.log` atfork, both fork suites
(5/5 each), Dash, GNU Make -j2 and complete MicroPython pass. MMU A/B/A/B
and Fibonacci(20)=6765 pass as well; a Wi-Fi scan returns 5 networks. After
the tests: tainted=0, no WARNING/BUG/OOM/panic in dmesg, 1724 KiB of RAM
free and 1568 KiB available. This frees flash, not 960 KiB of RAM.
The image does not yet include Bash, socat or nc; `/bin/sh` did not change.

## Restoring after stopping Neovim

`rootfs-programs.cramfs` was flashed and verified, 7819264 bytes (44 KiB free),
SHA256 `36bc317616e4876ed5143dd524bcfe4b4783e959191a67c5ad992df91da4978b`.
Kernel and data partitions were not replaced. Flash log:
`out/programs/flash-restore-programs.log`.

`board-restored.log` records atfork, MicroPython, Dash, Make and both
fork tests complete. The MMU runtime A/B/A/B passed as well and the Wi-Fi
scan returned 6 BSS. The hashes of MicroPython/libfork/atfork-test were
verified on the board.

**Additional open incident:** running `$(cat /proc/sys/kernel/tainted)`
in BusyBox's interactive login shell created a chain of `sh` processes
and two OOM events (sh and id); the command finished and the temporary processes
disappeared. The log must not be described as free of OOM. The code of
NOMMU hush keeps argv[0] to re-execute itself, which in that session is `-sh`,
and processes `/etc/profile` again: that is the probable explanation of the
recursion, pending a fix and an isolated test. `/bin/sh` was not
changed. The equivalent substitutions inside Dash pass their suite.
It was rebooted afterwards to leave a clean boot; final checks
in `board-final.log`.
