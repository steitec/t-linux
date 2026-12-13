# Experimental fork on the ESP32-S3's NOMMU Linux

To build the complete image, use [the integrated run](../../../build/README.md).
The results below keep the development history of the backend.

Local work on `mmu-poc`. No pushes. It does not modify `images/` or the original
build tree. It needs the experimental kernel; **do not run
`fork-test` or use this library on the original NOMMU kernel**.

Later tests with real programs: [Dash and GNU Make](real/README.md).
Both are installed and their batteries completed on the board. That test
found scheduling delays; the adjustment in kernel #7 is already flashed
and validated with normal scheduling. The times and regressions are in
that record; it does not need real-time priority.

## What it implements

`clone(SIGCHLD, 0, ...)`, without `CLONE_VM` and without `CLONE_VFORK`, creates a child
with its own PID, registers, `mm_struct`, maps and private memory.
The Linux scheduler runs both processes. Pipes, descriptors,
signals, `execve()` and `waitpid()` still go through the Linux kernel.

The initial backend is **copying memory banks when switching processes**,
not hardware remapping or instruction emulation. Each family of processes
keeps its original addresses; before another bank runs, the resident one is
saved and the incoming one restored. Read-only XIP code stays
shared and `MAP_SHARED` maps are not copied.

The backing is allocated in 4 KiB pages, without demanding a large contiguous
block. A list per `mm`, protected against interrupts, is used for the
context switch, and region references avoid freeing resident memory
while another process still uses it. Remote accesses through
`/proc` and ptrace look at the corresponding bank, not at someone else's resident one.

### Swap banks (`swap-banks.patch`) — this is the model that ships

> **This patch corrupts memory on the board and is disabled.** A clean
> build of `1af3a5b` took `Illegal instruction in kernel` in `sys_stat64` on
> one boot and an `Oops` in `__rb_erase_color` under `exit_mmap` on another, and
> bash declared itself restricted and closed on its own. All three are pages of one
> process appearing inside another, which is exactly what this patch moves.
> The host model (`test-reclaim.py`) passes, so what is wrong is not
> in the page accounting which that test covers. It is compiled with
> `FORK_SWAP_BANKS=1`, as a record of the attempt. What follows describes the
> design and the measurements, which were real, not what ships.
>
> **Update 2026-09-13.** Four structural defects were fixed in it, all in
> `nommu_bank_switch()`, which runs inside the context switch with the
> runqueue lock held and interrupts off (see incident 16 in
> DEVELOPMENT.md). The inconsistency latch that was added **never fired**:
> the page accounting is correct. Even so, ten factory boots
> against ten of the copy model on the same kernel give swap 2 FAIL / 1 PASS /
> 7 INCONCLUSIVE against copy 2 FAIL / 5 PASS / 3 INCONCLUSIVE. It stays off.
> The remaining difference is not one of accounting: the copy model keeps each
> process's memory in two places and the swap model in one, so the
> corruption of incident 15 is survivable with copy and fatal with swap.
> **Update 2026-09-14: it is back, and the default.** Incident 15 is
> closed: it was the firmware not invalidating the flash cache after Linux's
> writes, neither the RAM nor fork. With the fixed firmware, twenty factory
> boots with swap on: **20 clean, the latch never
> fired**, and swap working in all of them (`ForkSwitchMax` 13.8–14.3
> ms). The only thing that killed it was reading stale pages, which the copy model
> survived because it had two copies of everything and this one does not. `FORK_SWAP_BANKS=0`
> builds the copy one. Moving programs off `fork()` is still worth it and
> adds up: `make` and `jobq` at 0 kB, plus the rest at N−1.


The resident process has no backing of its own: its data is in the region
itself, so a set of pages in its name was dead weight. On a context
switch the content of each resident page is **swapped** with that of the
incoming bank, instead of saving and restoring; at the end, the incoming bank
holds the data of the outgoing process and simply changes owner. For N
processes on one region N−1 sets are needed, not N, and the first `fork()`
allocates one, not two.

The memory traffic per switch does not change: two loads and two stores per
word is what the two `memcpy` already cost. What changes is the footprint.
Measured on the board with `programbench` (peak of global backing during the run):
socat 296 → 144 KiB, MicroPython 512 → 384, Dash 560 → 420, Bash 892 → 800. The
exact half holds for a simple `fork()` of one region; a shell
battery keeps several processes alive at once, where N−1 against N is a smaller
fraction.

`bank_access()` disables interrupts per page, not for the whole requested
length: reading `/proc/PID/mem` of a banked process could ask for a `memcpy` of
512 KiB with interrupts off. The ceiling of private memory that can be banked is the
parameter `fork_bank_max_bytes`; it also bounds how long a context switch
with interrupts disabled lasts.

### Why there is no copy-on-write

It is not a limitation of this implementation but of the chip. The
ESP32-S3 reference manual (§15.6, *Unauthorized Access and Interrupts*) describes
what happens on a memory access without permission: "All write attempts will fail"
and "An interrupt will be triggered". The write is **discarded** and an
**asynchronous** interrupt arrives — not a synchronous data exception that would allow
copying the page and re-executing the `store`. Besides, only the first
violation is recorded. Without a resumable write fault there is no way to implement
COW, with or without the PMS module.

It does not change the registers of the external MMU used by `mmu-run`.
It is not memory protection: Linux still has `CONFIG_MMU=n`.

## ABI and use

The uClibc of this NOMMU toolchain omits `fork()`. `fork-compat.c` provides
the entry for single-threaded programs, through the Xtensa syscall `clone`.
It is included directly when linking the static test and is offered as
`/usr/lib/libfork.so.0` for dynamic Xtensa Linux FDPIC executables.

```sh
/usr/bin/fork-test
/usr/bin/fork-test-dynamic
fork-run /usr/bin/fork-test-dynamic
```

A new program can link with `-l:libfork.so.0`. `fork-run PROGRAM`
preloads that library with `LD_PRELOAD`; it does not transform architecture, ABI,
ELF format or incompatible libraries. It does not modify static binaries.
This is independent of `mmu-run`: **Linux programs do not run
as payloads of the MMU runtime**.

## Current limits, not to be hidden

- Single-processor Linux only. The other core can keep running IDF.
- It rejects fork with `mm_users != 1`: multithreaded fork and
  the general repair of locks inherited from libc are missing. The update
  documented in `../programs/README.md` adds up to 32
  `pthread_atfork` callbacks, tested on the board, but not multithreaded fork or
  unloading libraries with registered callbacks.
- Initial limit: 512 KiB of backed private regions per process.
  The RAM actually available can impose a lower limit. With swap
  banks, two processes with D private bytes need approximately
  2D: the resident memory plus a single backing set, which changes
  owner at every context switch.
- There is no COW, swap or demand paging (see "Why there is no
  copy-on-write"). Complete banks that change owner are
  swapped; the scheduling cost grows with D.
- It rejects private regions with pinned pages. It prevents new GUP
  pins of banked regions: DMA/async on those buffers is not supported.
- It does not support splitting or partially unmapping a banked region. Unmapping
  the complete region and ending/executing another process do free it.
- It does not support fork of private executable maps of files loaded in RAM;
  they need the coherence between the S3's I/D caches to be solved separately.
- It does not yet validate the extensions of shared memory, ptrace, complex
  signal handlers, concurrent multithreaded fork or partial allocation failure
  with a complete test battery. A failed duplication can
  leave the parent's backing allocated until its regions are unmapped.
- The generic path `dup_mm()` can return `ENOMEM` even when a
  restriction of the backend caused the rejection. That diagnostic needs improving.
- It does not imply that Neovim, CPython or a binary for another architecture work.
  Their dependencies have to be ported/linked, and flash, heap and stack measured.

## Reproducible local build

```sh
bash experiments/mmu-poc/fork/build-kernel.sh
bash experiments/mmu-poc/fork/make-image.sh
```

`build-kernel.sh` copies the existing Linux tree to `out/linux-fork`, applies
`kernel.patch` and enables `CONFIG_XTENSA_NOMMU_FORK=y`. It runs no cleanups
in the original tree. `make-image.sh` starts from `out/rootfs-probe.cramfs`,
keeps the runtime and MicroPython and adds the tests and the library.
Neither of these scripts flashes automatically.

The products are `out/xipImage-fork` (Linux partition, offset `0x140000`,
4 MiB at most) and `out/rootfs-fork.cramfs` (offset `0x540000`, 7.5 MiB at most).
`out/kernel-before-fork.bin` holds the backup of the 4 MiB of the
previous Linux partition, read directly from the board.

## Verification

The program tests independent global memory, BSS, stack and heap with
64 bidirectional exchanges over pipes, nested fork, fork + exec,
exit status, SIGTERM and eight additional create/free cycles.
The battery also runs on the host; that run checks the test,
**it does not show that the ESP32 kernel backend works**.

First physical run: five tests passed, but there were warnings from the
Maple Tree iterator. Its repositioning before each insertion was fixed
and the write lock of the child's `mm` added. That initial version
must not be treated as a clean run. Log: `out/fork-board.log`.

Fixed version on the board: **`6.11.0-forkbank #6`**, tested on
2026-09-05. Log: `out/fork-board-clean.log`.

- 4 batteries of the static executable and 4 of the dynamic one, plus 1 of the dynamic
  one through `fork-run`: **9/9 complete batteries, 45/45 test groups**.
- Each battery creates 13 children: **117 forks**, including the grandchildren;
  **576 bidirectional exchanges** over pipes.
- Backed private memory: 64 KiB in the static one, 96 KiB in the dynamic one.
- On the same boot, A/B/A/B of `mmu-run`, the MicroPython
  self-test and the 128 KiB heap of `mmu-tools` passed.
- `tainted=0` at the end and no real matches of WARNING, BUG, Oops,
  OOM or panic in `dmesg`. Uptime at the start of the tests: about 19 s; at the end: 242 s.
- Wi-Fi: a scan on `espsta0` returned 7 BSS. The first attempt used
  `wlan0` by mistake and returned `No such device`; it was not a driver fault.
- Free RAM: 1580 KiB before, 1288 KiB after the batteries; cache/buffers
  went from 752 to 1392 KiB. This does not prove the absence of leaks on every
  path; it does show that the repeated runs completed without OOM.
- SHA256 of both tests and of the library verified on the board.
- Host: normal battery and ASan/UBSan complete; LeakSanitizer disabled
  because of the environment's restriction. Scripts checked with `bash -n`.

Images verified by esptool when flashing:

| File | Bytes | SHA256 |
|---|---:|---|
| `xipImage-fork` | 3432520 | `4746034851964b8c27ae21f1fe1a346a061502c8d06b4e3621d2092a3768007e` |
| `rootfs-fork.cramfs` | 7147520 | `297fc5fed3ab418bc17a1168df49334af38744830850532810daf5ae65dfefd3` |
| `fork-test` | — | `4428607d7a4091f884b7e849a0ea8bcf33d018e10315cef0c6b02c25fa561daf` |
| `fork-test-dynamic` | 10336 | `04a5f4275de77ee82ea339058017c2445dd0a31ab0d7f571aba3dd1d25b19daf` |
| `libfork.so.0` | 4028 | `b575738a366a5dad4d313ec8d888accebd04770ea8ff15faaa6084e90425e643` |

The binaries change hash if the kernel is rebuilt with another date or
build number. The saved patch corresponds to the fixed code;
its reverse application was verified with a dry run on `out/linux-fork`.
