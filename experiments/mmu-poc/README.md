# Experimental MMU runtime — ESP32-S3 Linux

Complete image from clean sources: [build and tests](../../build/README.md).

Latest state of the userspace: [fork recovery, measurements, queue and profiles](programs/USERSPACE-UPGRADE.md).
The runtime described here is still independent of that kernel backend.

Local work on `mmu-poc`, no pushes. Only N16R8 with this NOMMU Linux.
It runs native code in PSRAM by using the S3's external memory MMU.
**It does not emulate a CPU or Linux, and it does not implement a process MMU or Linux binary compatibility.**

History: [data](RESULTS.md), [first launcher](EXECUTION-RESULTS.md).
Those records keep their own versions and hashes; they do not describe the current image.
Multi-page runtime and MicroPython: [results](RUNTIME-RESULTS.md).

There is also an independent integration in the kernel for
[fork with software memory banks](fork/README.md). Do not attribute that
support to `mmu-run`: it needs `xipImage-fork` and the libc compatibility layer.
The text below describes the remapping runtime, not the fork backend.

## Using it on the board

```sh
mmu-run info
mmu-run self-test
mmu-run run /usr/share/mmu/fib.elf 20
mmu-run run /usr/share/mmu/pages.elf 17
mmu-tools heap-test
mmu-tools cat /etc/hostname
mmu-tools wc /etc/passwd
mmu-tools copy /etc/hostname /tmp/mmu-hostname-copy
micropython-mmu -c 'print(2 ** 100)'
micropython-mmu /usr/share/mmu/selftest.py
micropython-mmu -c 'import mmu; print(mmu.read("/etc/hostname"))'
```

`run` passes one numeric argument and shows the result. `exec` passes arguments
and services; it uses the result as the exit code (0–125; others become 1).
The wrappers use `exec`. Timeout: 2 s in `run`, 10 s in `exec`.

The window is switched on while the program runs and off when it exits: `info` must show
`OFF mapped=0/12`. The payload can be loaded from flash or `/tmp`; the Linux
launcher stays in flash/XIP. There is no global switch that converts binaries.

## Memory, ABI and services

- Up to 12 private 64 KiB pages, allocated one by one with `mmap`.
- Code/literals at `0x43000000`: up to 512 KiB, the first 8 pages.
- Data/BSS at `0x3d080000`: up to 256 KiB, the last 4 pages.
- Only pages present in LOAD segments are allocated. Gaps stay invalid.
- Loading in parts: headers of up to 1076 bytes, without copying the whole ELF to RAM.
- ELF of up to 1 MiB, without overlaps, W+X, TLS or a dynamic loader.
- Services: console, regular files, clock and a heap of up to 128 KiB / 32 blocks.
- Up to 16 files and 4096 bytes of IO per call.
- Only new files `/tmp/mmu-*` can be created, without subdirectories,
  overwriting or following symlinks. Existing files can be read.

SDK entry point (`sdk/`):

```c
uint32_t mmu_main(uint32_t argument, const struct mmu_api *api);
```

Payload CALL0 non-FDPIC; host CALL0/FDPIC. `sdk/call.S` adapts the call and the GOT.
The Linux libc is not linked into the payload. See `payloads/tools.c`.
ELFs from the first one-page experiment must be recompiled: the data area changed.

## MicroPython

Minimal port of **MicroPython v1.26.0**, not CPython. Its interpreter/compiler runs
natively through the MMU window. Scripts of up to 16 KiB; 96 KiB GC heap;
40 KiB stack check. The launcher reserves 64 KiB of Linux stack and 32 KiB
for signals. It includes big integers, the compiler, GC and the `mmu` module.
No float, external packages, pip, `machine`/ESP-IDF modules or REPL.
Use `-c` or a `.py` file.

```python
import mmu
text = mmu.read("/etc/hostname")
mmu.write("/tmp/mmu-example.txt", text)  # new file
print(mmu.ticks_ms())
```

`mmu.read/write` work with texts of up to 16 KiB; they are not a complete POSIX
API nor the builtin `open()`. The GC keeps stack roots and CALL0 registers.
Internal exceptions use `micropython/setjmp.S`.

## Building

It needs the project's Linux Xtensa CALL0/FDPIC toolchain and S3 dynconfig, plus
the Buildroot image generators. Download the official sources once:

```sh
git clone --depth 1 --branch v1.26.0 --single-branch \
  https://github.com/micropython/micropython.git out/micropython-src
bash build.sh
bash build-micropython.sh
bash test-host.sh
bash make-test-images.sh
```

The scripts accept another `esp32-linux-build/build` path as the first argument.
MicroPython must be clean at commit
`4ce2dd2cdab6e57f3982fc899f15a2103d71b0be`. Upstream is not modified.
Its MIT license is installed in `/usr/share/licenses/micropython/LICENSE`.
Artifacts/downloaded sources/logs go to `out/`, which Git ignores.
The tests use ASan/UBSan; LeakSanitizer is disabled because of the ptrace restriction.
Payloads need `-mno-fdpic`, `-Wl,-m,elf32xtensa` and `payload.ld`.

`make-test-images.sh` builds, tests and validates; it **never flashes or publishes**.
`out/rootfs-probe.cramfs` goes to `0x540000`.
The mitigation `out/etc-no-history.jffs2` goes to `0xd0000`, only when that
partition has to be replaced. `images/` stays untouched.

## Limits and security

Trusted code only. **It is not a sandbox**: it shares addresses/hardware with
Linux. There is no isolation, protection, demand paging, swap or `fork`.
It does not enable Neovim or arbitrary executables by itself.

The transactions briefly pause core 0/IRQs and synchronize the caches; the payload
runs with both active. `flock` on `/run/mmu-window.lock` coordinates the launcher
and the data diagnostic, but does not protect against other writers of the registers.

Timeout, INT/TERM/HUP/QUIT and SEGV/BUS/ILL/FPE try to clean up maps and resources.
The services block signals temporarily, so as not to jump out of the allocator
or leave resources unregistered. A service blocked in the kernel can delay
the signal. SIGKILL/OOM/corruption can prevent the cleanup.
On `FATAL` it keeps the pages: **reset the board, do not kill the process**.
No cache faults have been injected to validate that extreme recovery.

Console over **COM**, 115200 baud. `serial-probe.py --session` keeps a
single connection and receives JSON. The first experiments used `HISTFILE=/dev/null`
after problems with hush and JFFS2. The later userspace fixes the hush
recursion and has native persistence tests in [home](programs/HOME-USERS.md)
and [cron](programs/CRON.md). Those results do not validate every possible
write from a payload of the remapping runtime.

References: [Espressif](https://docs.espressif.com/projects/esp-idf/en/v5.3.2/esp32s3/api-reference/system/mm.html),
[MicroPython v1.26.0](https://github.com/micropython/micropython/tree/v1.26.0).
