# Extending the userspace and fork

Local work, no pushes. The host tests do not replace those on the board.

## Completed and tested on 5 September 2026

1. Recover backing pages when a single owner remains.
2. Measure flash, RAM, fork backing and times per program.
3. Bash for the user's login; BusyBox sh for the services.
4. Keep NOMMU hush from re-executing a login in substitutions.
5. Job queue with a process limit and admission by memory.
6. Extend the tests of processes, descriptors and allocations.
7. Compare size optimization and LTO, keeping only tested results.
8. Select programs and estimate/check images before flashing.

All eight points are implemented. The technical detail, the build
decisions and the limitations are in [USERSPACE-UPGRADE.md](programs/USERSPACE-UPGRADE.md);
the numbers per program in [MEASUREMENTS.csv](programs/MEASUREMENTS.csv).

The original battery was run with Linux `6.11.0-forkbank #10`, Bash only for the
user's login and BusyBox for `/bin/sh` and the services. An image without
Bash was tested too: the fallback login worked, and the complete image was then restored.

- Physical recovery: the parent's backing **0 → 124 → 0 KiB**.
- `process-test`: **10/10**, plus three complete repetitions; the suites for
  shells, Make, MicroPython, network, queue, static/dynamic fork,
  atfork and the original MMU experiment passed as well.
- Final rootfs: **7,786,496 bytes**, leaving **77,824 bytes (76 KiB)**.
- At the end: `ForkShadow=0 KiB`, `MemAvailable=1292 KiB`, kernel without taint
  or BUG/WARNING/OOM/panic in the log of that test.

CPython and Neovim are not added. It is not a complete MMU, COW or isolation:
the limit of 512 KiB private per fork and the restriction of no multithreaded
fork remain. The LTO variants that failed on the board were not installed.

## Later console adjustment

Kernel #11 installed: the messages `nommu: fork-bank: parent=...` are
off by default and can be enabled with the sysfs parameter
`/sys/module/nommu/parameters/fork_bank_trace`. Kernel errors are not
silenced and `/bin/sh` is not changed. Rootfs and user data unchanged.
The physical test checked 20 commands without traces, explicit activation and
another 20 commands without traces after switching them off. Process-test 10/10,
Dash and Bash passed again; recovery of the parent 0 → 124 → 0 KiB.

Artifact `out/real-bins/xipImage-fork-quiet`, 3,432,520 bytes, SHA256
`77ed81553dd833f988035efd827cb616ba55cdddf5eae265ce6e0f5abb2990d4`.
The previous kernel #10 is kept. Logs: `out/flash-kernel-quiet.log` and
`out/programs/console-cleanup-tested.log`.

## Restore point

- Kernel: `out/real-bins/xipImage-fork-slice`, SHA256
  `be8ee4b2b104e79a6570a9fb4efc828e772466c0cec28a7bcea4930ef33681f7`.
- Rootfs: `out/programs/rootfs-shell-tools.cramfs`, SHA256
  `13a96d662b6cfc2b6ad13fba491db4a716848692b16f97c45b58aadc71b13733`.
- The data partitions and the repository's stable images are kept.
