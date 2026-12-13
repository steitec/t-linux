# Real binaries: Dash and GNU Make

Local experiment of 2026-09-05. No pushes or changes in `images/`.
Board: ESP32-S3 N16R8; Linux `6.11.0-forkbank #7`; COM console.
The initial measurements with #6 are kept below as history.
The historical logs used the names `dash-fork` and `gmake-fork`;
the new images and the scripts now install `dash` and `make`.

## Installed and physically tested

| Program | Binary | Size | Result |
|---|---|---:|---|
| Dash 0.5.12 | `/usr/bin/dash` | 154488 bytes | Complete battery passed |
| GNU Make 4.4.1 | `/usr/bin/make` | 297480 bytes | Complete battery passed |

They are original programs compiled for Xtensa Linux FDPIC, linked with
`libfork.so.0`. They are neither `mmu-run` payloads nor toy reimplementations.
The only source change in each program adds a declaration of
`fork()` missing in the NOMMU headers. The licenses are kept in the rootfs.
The default shell `/bin/sh` was not replaced.

Dash keeps its original `vfork()` path for certain external commands;
the tested subshells, pipelines and substitutions use `fork()`.

Make uses `vfork()`: it only launches a recipe and calls `exec`, so it never needs
the copied backing, and `vfork()` on NOMMU copies nothing. It used to be configured
on purpose without `posix_spawn` or `vfork` to exercise the backend's `fork()`,
which cost a complete copy of the private memory per live recipe.
`posix_spawn` is still ruled out, but for a concrete reason: the `__spawni()` of
this uClibc returns `ENOSYS` on NOMMU as soon as it gets file
actions, and Make always passes them. `readelf` confirms that the compiled Make
imports `vfork` and not `fork`.

Tests run:

- Dash: private variables in a subshell, substitution with a three-stage
  pipeline, two background jobs with `wait`, exit code of the
  child, USR1 trap and ten nested substitutions.
- Make: two recipes with `-j2` and presence files that check that
  both are active, final dependency, up-to-date target (`-q`),
  dry run (`-n -B`) and a recipe that fails with 7; Make returns 2 as the
  test expects. The message `Error 7` is intentional, not a failure of the battery.

```sh
dash /usr/share/fork-real/dash-test.sh
dash /usr/share/fork-real/make-test.sh
make --version
```

Both batteries reached their final success messages with normal
scheduling on kernel #6. The first Dash run exceeded the 45 s
timeout; it kept advancing and was interrupted by hand before it ended.
The second one did complete the six groups. The interrupted one is not counted as
passed. The later `wait` from hush failed because it had already reaped the
child: the success of that repetition rests on the script's final marker
with `set -eu`, not on that `wait`.

## Real problem found: scheduling and copies

Physical measurements with kernel #6, kept in `out/real-bins/board.log`:

| Test | Normal policy | SCHED_FIFO priority 1 (diagnostic) |
|---|---:|---:|
| Ten subshells `( : )` | 0.88 s | Not measured |
| `x=$(printf x \| cat)` and check | 63.77 s; 60.17 s in the kernel | 0.28 s |
| Complete Dash battery | Completed, slow; no complete `time` measurement | 1.37 s |
| Complete Make battery | Completed, slow; no complete `time` measurement | 2.18 s |

The comparison points to the interaction of the scheduler with the bank
copies; by itself it does not prove every detail of the cause. The kernel has
a base slice of 0.75 ms, while copying banks can exceed that time.
The FIFO test does not permanently change the policy of the shell or
of other services. FIFO is not recommended as a solution: it can delay
other processes. `RT throttling activated` was seen, without Oops or panic.

`scheduler.patch` was prepared: a slice of at least 50 ms only for entities
of tasks with active banks, in normal fair scheduling. It does not change
the priority to real time; tasks without banks keep their slice.
**This adjustment has already been flashed and tested on the board.** The first attempt
was rejected by the automatic reviewer; work continued only after
the user enabled more access and authorized the flashing again.
Possible cost: higher latency between CPU-bound tasks with banks.

The local build finished correctly: kernel `#7`, image of
3432520 bytes, SHA256
`be8ee4b2b104e79a6570a9fb4efc828e772466c0cec28a7bcea4930ef33681f7`.
File: `out/real-bins/xipImage-fork-slice`. The two patches match
the compiled tree (reverse application checked with a dry run). It was written at
`0x140000` and esptool verified the content; `uname` confirmed #7. Rootfs,
bootloader and data partitions were not rewritten in that step.

When the console of the initial session (#6) was closed: `tainted=0`, uptime 782.69 s, no reboot during the
tests. After the FIFO batteries: 1608 KiB free, 1036 KiB of buffers/cache.
It is not an exhaustive test for the absence of leaks. COM was closed normally.

## Reproducing

```sh
bash experiments/mmu-poc/fork/real/fetch.sh
bash experiments/mmu-poc/fork/real/build.sh
bash experiments/mmu-poc/fork/real/make-image.sh
# Build the kernel with the tested scheduling adjustment
bash experiments/mmu-poc/fork/real/build-kernel-slice.sh
```

The Dash download came from Debian's official archive because the author's
server did not respond. SHA512 compared with `package/dash/dash.hash` of the
local Buildroot. Make came from `ftp.gnu.org`; the MD5 matched the official
announcement of 4.4.1. `sources.sha256` pins both tarballs to repeat the build.
Sources: [original Dash at Debian](https://deb.debian.org/debian/pool/main/d/dash/),
[GNU Make](https://ftp.gnu.org/gnu/make/),
[announcement of Make 4.4.1](https://lists.gnu.org/archive/html/info-gnu/2023-02/msg00011.html).

Guile, translations and plugin loading were disabled in Make. There is no
new C compiler on the board: Make can run recipes and organize
dependencies, but that does not imply being able to compile C there without a compiler.

## Installed image

`out/rootfs-real.cramfs`: 7507968 bytes; 356352 bytes are left in the 7.5 MiB
partition. It includes both programs, tests, licenses and the previous
experiments. esptool verified the hash when writing; kernel/bootloader intact.

SHA256:

```text
31bd1215eac99596125cb5f1775a11eba49ced46f062f6509ba3639ce456fdad  rootfs-real.cramfs
4cde05d80d9f3d4b1cdab856cd756ebb0d70b42d771bb1cfc2fa825ddd03b77b  dash
a47760aa2f4b35b1c9dd10f2bfa103445796c2e77cbc578496e6fbb79868f81d  make
```

## Physical validation of kernel #7 (normal scheduling)

Complete log: `out/real-bins/board-slice.log`. The shell and the CPU-bound
test reported `SCHED_OTHER`, priority 0. No program of this
session was raised to SCHED_FIFO. No `RT throttling` was found in dmesg.

| Test | Four runs (real seconds) |
|---|---|
| Minimal pipeline and check of the result | 0.29 / 0.41 / 0.29 / 0.30 |
| Dash battery, six groups | 2.05 / 1.64 / 1.68 / 1.83 |
| Make battery, four groups, includes `-j2` | 2.53 / 2.80 / 2.91 / 2.39 |

The eight complete batteries and the four pipelines ended with status
0. The pipeline that earlier took 63.77 s no longer showed that delay in these
four repetitions. They are short samples, not guarantees of maximum latency.

Regressions passed on the same boot:

- `/usr/bin/fork-test` and `/usr/bin/fork-test-dynamic`: 5/5 each,
  including nested fork, exec, pipes, signals and repeated freeing.
- MMU A/B/A/B and multi-page payload `pages.elf 17` → 20890617.
- MicroPython self-test and the 128 KiB heap test of `mmu-tools`.
- Wi-Fi: a scan on `espsta0` returned 7 BSS.
- Two CPU-bound children completed 1500 iterations each: 8.24 s total.
  Both kept their own counters and were reaped with `wait`.
- Child in a busy loop ended by SIGTERM: status 143; the complete
  operation, which includes `sleep 0.2`, in 0.54 s.
- The SHA256 of Dash and Make read on the board matches the local binaries.

Test incident on record, not to be hidden: the first calls of
`fork-test` and `fork-test-dynamic` without an absolute path failed only in
their self-exec (`execl(argv[0], ...)`, which does not search PATH). They were repeated with
`/usr/bin/…` and passed. The installed version of the test needs those paths;
the rootfs was not rewritten to fix this convenience.

Final measured state: `tainted=0`, no WARNING/Oops/BUG/OOM/panic in dmesg;
uptime 185.35 s, against about 15 s at the start of the tests, without reboots.
Free RAM 1800 → 1012 KiB; buffers/cache 704 → 1652 KiB. Temporary test
files were created and the caches grew; this shows neither a leak
nor its absence. The final available memory reported was 1160 KiB.

Open: measure latency and RAM pressure with larger loads; raise the
limits of the backend and test more programs. None of this yet amounts to
support for Neovim, multithreaded fork or complete memory protection.
