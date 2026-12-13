# Remapped native execution — 2026-09-05

ESP32-S3 rev. 0.2, N16R8, Linux 6.11 NOMMU. Local branch `mmu-poc`.
Only the experimental rootfs was flashed at `0x540000`, over COM/UART.
Esptool verified its hash. Kernel, firmware and `/etc` of the previous phase unchanged.
No push or publication. The original images of the repository were not touched.

## What works

`mmu-run` loads a freestanding Xtensa CALL0 ELF into a private PSRAM page,
activates its code/data views, calls it and deactivates the window on exit.
It is native execution: it emulates neither a CPU nor Linux. Nor does it implement a process MMU.

Over a single COM connection, without rebooting between tests:

- 22/22 `mmu-run self-test` passed: one initial, twenty consecutive ones sent
  individually from the PC and one after the intentional instruction fault.
- 88 A/B/A/B calls with **the same entry `0x43000004`** and different code.
  Results 103, 1006, 106, 1012 in every trial; independent persistent state.
- Reading the data from the native pages after switching the alias off: correct.
- Fibonacci(20), payload stored in flash: **6765**.
- Fibonacci(47), payload copied to `/tmp` and loaded by `mmu-run`: **2971215073**.
  This is NOT equivalent to running a normal Linux ELF directly from `/tmp`.
- Infinite loop: SIGALRM after 2 s, exit **142**, window off.
- Termination with SIGTERM: exit **143**, window off.
- Intentional illegal instruction at the payload's entry: SIGILL, exit **132**,
  window off; the following A/B trial passed again.
- Second launcher while a payload was active: rejected by `flock` with
  `Resource temporarily unavailable`; the first one could clean up normally.
- Linux FDPIC ELF `/usr/bin/mmu-probe` presented as a payload: rejected before mapping.
- Regression of `mmu-probe --remap-esp32s3`: passed (65,536 comparisons).
- Final registers: `0x600c5400 = 0x4000` (invalid alias),
  `0x600080bc = 0` (core 0 not paused).
- WiFi scan afterwards: 8 BSS found; core 0 kept responding.
- Observed uptime: 24 s at the start, 160 s at the end, without a reboot.
- Free memory observed before/after the extended run: 1812/1716 KiB;
  buff/cache: 876/972 KiB. This is neither a measurement of the peak nor proof that
  there are no long-term leaks.

There were 94 recorded payload activations, counting Fibonacci, timeout,
TERM and the invalid instruction. The printed `window_switch` times were
26,951–119,066 cycles (approx. 112–496 microseconds at 240 MHz).
They include caches and table; they do NOT include ELF loading or execution, and do not
represent a Linux context switch. They were not used as evidence of a faster system.

Complete log: `out/execute-board.log`, local and ignored by Git.
The only illegal instruction message of the kernel belongs to the deliberate
test at `0x43000000`; there was no OOM or unexpected fault in this run.

## Repeating it from the Linux console

```sh
mmu-run info
mmu-run self-test
mmu-run run /usr/share/mmu/fib.elf 20
mmu-run run /usr/share/mmu/timeout.elf 0
echo $?
mmu-run info
```

For repetitions, send individual commands from the PC: do not use complex
hush loops on this NOMMU Linux (see the earlier documented failure).

The SIGILL test copied `timeout.elf` to `/tmp/mmu-fault.elf` and replaced its
first three code bytes, file offset `0x1000`, with zeros (`ill`).
It did not alter the installed executables or the firmware.

## Local validation and artifacts

`bash build.sh`: GCC with `-Wall -Wextra -Werror`; inspection of the disassembly
of the payload and of the launcher's CALL0/FDPIC call.
`bash test-host.sh`: pure diagnostic, 160 format/limit checks,
50,000 deterministic mutations and validation/copy of the four real ELFs,
with AddressSanitizer and UndefinedBehaviorSanitizer reporting no errors.
LeakSanitizer disabled because of the environment's ptrace restriction.
The generator validated the cramfs and the partition size before flashing.

```text
rootfs-probe.cramfs (6635520 bytes)
40177a7f5e2cd24d59d8c1b1cb3ff61a948d5ab2e2340c592d9588e96966b39b
mmu-run (82048 bytes, static/XIP)
3fdbb8baca2c0cb7a520cf8ffccd401fa59eba3d5822ac0247da2b26df72206e
counter-a.elf
cd1f6938ca03fb13857fd71037ae9c13d042d9dc3ef0360de9ccb3dfc4f41925
counter-b.elf
390b7338fce230147a6a5f1e1c89bf69120c1b64b0904e4d7cbc4e4713be031e
fib.elf
eb8234996c8a43ea5bc1ed6c5d670955e75ca0a609589f3b0a4d8465129d041f
timeout.elf
c67694d524c47d1a5d225b2c57f035a166c3f05401b9de7dd7077c2129097742
```

## Limits still open

- One 64 KiB page per payload: 32 KiB code/literals and 32 KiB data/BSS.
- Its own function ABI, without libc, payload syscalls, TLS, dynamic linking
  or a Linux process loader. This does not enable Python or Neovim.
- There is no isolation/protection, demand paging or `fork`.
- Trusted code only. SIGKILL/OOM or corruption of the runtime can leave the
  window active; the handlers do not turn this environment into a sandbox.
- Recovery from cache faults was neither injected nor physically validated:
  its path keeps the pages and demands a reset. Do not kill that process.
- The hush history stays disabled as a laboratory mitigation;
  general writing to JFFS2 was not fixed.
