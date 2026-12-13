# Status line: implementation plan

**Goal:** time, WiFi and battery in a fixed line at the top of the display.
**Spec:** `docs/superpowers/specs/2026-12-12-status-line-design.md`
**Execution:** in one session, one commit after the test on the device.

## Interface
Sysfs file `/sys/class/graphics/fb0/status`, mode 0644:
- write: `left\tcentre\tright`, `~` switches to grey and back, empty = clear the line
- read: `on` or `off` (display off); `poll()` reports every change

## Tasks
- [x] **Driver** (patch 0076): dts `status-lines = <10>`; `yres` is 10 smaller,
      the last 10 lines of the framebuffer appear at the top. Without the
      property nothing changes. Check: the console reports 23 lines.
- [x] **Program** `programs/statusbar.c`: waits with `poll()`, writes only
      changes, sleeps while the display is off.
      The test `statusbar-test.c` runs on the host during the build.
- [x] **Scripts**: `display status on|off` (`STATUS` in `/etc/display.conf`,
      default on), `/etc/TZ`, `/run/clock-set` after NTP. Tests in `test-services.py`.
- [x] **Device**: line, `vi`, `clear`, display off/on, memory use.

## What to watch for
- Clock only restored after the start: `--:--`, not the old time
- Clock set by hand with `date -s`: the time appears
- Display was off for long: the right time at once when it wakes up
- Old `/etc/display.conf` without `STATUS`: the line is on
- WiFi connected but without an address: grey
