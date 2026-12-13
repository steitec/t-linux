# Multi-page runtime and MicroPython — 2026-09-05

ESP32-S3 rev. 0.2 N16R8, native Linux 6.11 NOMMU, COM connection at 115200.
Work on `mmu-poc`, without commits or pushes in this phase. Original kernel and
firmware; experimental rootfs updated. `images/` did not change.

## Final result on the board

Complete local log: `out/runtime-python-board.log`.
A single serial session and a single boot during this run (uptime 18–310 s).

- **11/11 multi-page tests**: `pages.elf` crosses the 64 KiB code limit
  and uses 160 KiB of BSS. It checks the initial zeros, writes/reads the whole buffer
  and calls a function located in another instruction page.
  Correct result: **20890617**, mask `0x703`, 5 private pages.
- **11/11 MicroPython self-tests**: Fibonacci(20/47), big integers,
  lists/dictionaries, classes, exceptions and GC stress with retained roots.
- `print(2 ** 100)` produced **1267650600228229401496703205376**.
- The interpreter used 7 pages at once, mask `0x13f`, entry `0x43057018`.
- `import mmu`: reading `/etc/hostname`, creating a text file in
  `/tmp/mmu-python-test.txt` and reading/verifying its content: correct.
- Attempt to create `/tmp/not-allowed.txt`: rejected, OSError 1.
- Attempt to overwrite its own existing file: rejected, OSError 17;
  original content checked afterwards.
- Deliberate `ValueError`, `SyntaxError` and `MemoryError`: exception printed,
  code 1 and window off. The request for a 4 MB list was rejected
  by the interpreter's heap, without the OOM killer stepping in.
- Infinite loop in Python: 10 s timeout, code 142, map off and
  recorded recovery of the **98304 bytes** of the GC heap.
- SIGTERM to Python: code 143, the same shutdown and heap recovery.
- During that execution `info` showed `BUSY mapped=7/12`; a second launcher
  was rejected by the shared lock. At the end: `OFF mapped=0/12`.
- Utilities: 128 KiB heap, allocation limit, reuse and rejection
  of a double free passed; copy to `/tmp` checked byte by byte with `cmp`.
- Intentional instruction fault with open resources: SIGILL, code 132,
  map off, one file closed and 65536 bytes recovered.
- A/B/A/B regression: 2/2 passed in this run; regression of the original
  data diagnostic: 65536 comparisons passed.
- WiFi after the run: **8 BSS** found.
- Final state: 12 invalid entries and pause register `0x600080bc = 0`.

37 executions of the launcher ended leaving `MMU OFF` in the log.
The Python errors, the SIGILL and the timeout are intentional tests, not
unexpected failures. There was no `SESSION_ERROR`, allocator failure or kernel OOM
in this final run.

Observed memory: 1860 KiB free at the start and 1324 KiB after the main run;
buff/cache grew from 824 to 1356 KiB. It is not a precise measurement of the peak nor
proof that there are no long-term leaks.

## Intermediate failure, fixed

`out/multipage-board.log` keeps the first eight-page version.
The services worked, but the large program failed **before activating the
mapping**: `posix_memalign(65536, 65536)` ended up causing a request of 200704
bytes in uClibc/NOMMU, and Linux found no order 6 block.

It was replaced with an anonymous 64 KiB `mmap` and validation of its alignment and map.
The complete copy of the ELF was also removed: bounded headers are now validated
and the segments are read directly into each private page. The 11 tests of the
large program and the 11 Python tests that followed verify this fix.
The intermediate failure is not counted as a success.

## Implementation and scope

Window of up to 12 pages: 512 KiB of instructions/literals and 256 KiB of
data/BSS. Only the pages in use are allocated. Up to 7 at once were tried;
the maximum capacity depends on the available RAM, all of it is not guaranteed at every boot.

Own CALL0 non-FDPIC SDK, bridge to the launcher's CALL0/FDPIC services:
console, regular files, clock and bounded heap. Pending resources are closed
on exit or when recovering from signals. Creation is limited to new `/tmp/mmu-*`.
A 64 KiB Linux stack was added through GNU_STACK; signals use an alternate stack.

Official MicroPython v1.26.0, commit
`4ce2dd2cdab6e57f3982fc899f15a2103d71b0be`, upstream not modified.
Own port in `micropython/`; license installed next to the program.
Scripts of up to 16 KiB, 96 KiB GC heap, big integers, no float or external
packages/pip/REPL. It is not CPython. See [use and limits](README.md).

This runs a real interpreter through the remapped window, but **it is not a
process MMU nor a general loader for Linux ELFs**. It adds no isolation, `fork`,
swap, or automatic compatibility with Neovim. SIGKILL, corruption or a cache
fault can still demand a reset. General JFFS2 writing is still open.

## Build and artifacts

- GCC with warnings treated as errors; assembler files without stack warnings.
- ELF validation: **163 cases + 50000 mutations**, ASan/UBSan.
- Service tests: files, creation policies, heap and cleanup.
- ELF of the 7 payloads validated, including MicroPython.
- Cramfs validated and size checked against the partition before flashing.
- Esptool verified the written hash; only the rootfs was written at `0x540000`.

```text
rootfs-probe.cramfs (7081984 bytes)
935fffa28ac78cd80b84b78f2d4fb64f8c432c2940ddbae5e97a1b31b195d6c1
mmu-run (87484 bytes)
70ee696aa08113a9d323331b68a2950915ab1b868e37f3528120ae33ffe4a186
micropython.elf (384460 bytes)
adba5b31cca53d698ce59d3955ec277e4179e4e1d76274e0957abe3428457d18
```

Binaries and complete logs are in `out/`, ignored by Git. The image
generator now includes the local tests and does not flash or publish by itself.
