# Physical result — 2026-09-05

This record keeps the original **data** trial and its hashes.
The later execution phase is in [EXECUTION-RESULTS.md](EXECUTION-RESULTS.md).

ESP32-S3 revision 0.2, 16 MiB flash, 8 MiB PSRAM. COM/UART console.
Native Linux 6.11.0, original kernel and firmware; experimental rootfs
with two XIP diagnostics and a test `/etc` with the history disabled.

## Accepted trial

40 individual calls, 20 static and 20 dynamic, sent from
the PC over a single serial connection. No shell loops on the board.

- 40/40 passed; 160 A/B changes of the window `0x3d000000`.
- 2,621,440 comparisons of 32-bit words through the window.
- Writes through the window also verified from the native addresses.
- At the end: MMU entry `0x100 = 0x4000` (invalid) and core
  pause register `0x600080bc = 0x00000000`.
- Average: 2,614,380.9 cycles, about 10.893 ms at 240 MHz **per complete trial**.
  It includes synchronizations, four mappings, reads and writes; it is NOT
  a measurement of the cost of a context switch or of a single MMU entry.
- There was no OOM, SIGSEGV or check error in this series.
- `uptime` advanced from 10 to 81 seconds without a reboot.
- Free memory: 1892 KiB at the start, 1640 after 20 trials and 1876 after 40.
  It is not a precise measurement of the process's memory peak.
- After the trials `iw dev espsta0 scan` ended with code 0 and
  found 6 BSS: the firmware on core 0 kept responding.

A representative output:

```text
Remap: switches=4 comparisons=65536 cycles=2613324 stage=13 fatal=0
PASS: read/write A -> B -> A -> B, native readback, alias OFF.
```

Complete local log: `out/remap-clean.log` (ignored by Git).

## Failures kept, not counted as success

- From `/tmp` the dynamic ELFs failed in the loader and the static one
  produced SIGSEGV, although the SHA-256 matched. The same diagnostics
  worked from flash/XIP. Execution from RAM is still open.
- With the original history even `echo READY` blocked before giving
  output. Hush writes the history before running the command. With
  `HISTFILE=/dev/null` the tests could continue: it is a laboratory
  mitigation, not a repair of the general path for writing to flash.
- An attempt to repeat through a complex hush loop piled up processes
  and triggered the OOM killer. The board was rebooted and that method replaced
  with the 40 individual calls documented above.

## Artifacts of the trial

```text
rootfs-probe.cramfs
b01fef2ebfad23c27e0556d9b9a42d9ec3d13a7cb8267f5f2c91e9158b089bb4
etc-no-history.jffs2
10da6e48baad27e00018b09404f117eb09e0c0b9d6ff234e338f4cbae2bdfc2b
mmu-probe (79448 bytes)
4f7543cba55f8ff5c00033e51a1de4121470c58c02b4fd9d73ee7e6ce0ab48e1
mmu-probe-dynamic (13612 bytes)
5959b0c3bc782ca6cafeda4c5ac5f13448bc0c4845d262ae74ce931123b45c48
```

The original images in `images/` were not modified. The board was
reflashed, including its earlier configuration and data, with authorization.
There were no pushes or external publication.

## Limit of the test

It demonstrates reversible remapping of **data** through the S3's external MMU,
without emulating a CPU or Linux. It does not demonstrate running code through that window,
virtual memory per process, isolation, `fork`, or compatibility with Neovim.
