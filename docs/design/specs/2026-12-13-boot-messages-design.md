# Boot messages and login picture on the T-Deck

**Intent:** the start takes about 26 s with an empty screen. It should be
visible that the T-Deck is working, and the login should look like T-Linux.

**Measured 2026-12-13:** loader and kernel 5.6 s, services 8.8 s, SD card 11.4 s.

**Approaches**
- Start messages of the scripts only: no new kernel, but empty for the first 5 s.
- *Chosen:* kernel log and start messages: something to see as soon as the
  display driver runs. Needs a new kernel; drawing costs time, to be measured.

**Boot messages**
- Device tree: no `quiet`, so the kernel log reaches the display and USB.
- The start scripts write to the display as well as to USB.
- At the end of the start the console level goes back to 4 (errors only), so
  that the kernel does not write into the login. `bootlog verbose` keeps it at 8.
- `S48sdcard` mounts the card without calculating the free space. `sd` still
  shows it; its first call takes longer.

**Login picture**
- After the start the screen is cleared, then picture, welcome and login.
- At most 53 columns and 23 lines. Pure ASCII. The same on USB, not cleared there.
- Only facts that stay true: after a logout the same picture appears again.
  WiFi and battery are in the status line already.
- The kernel version is filled in by getty, the line for /home at the start.
- The host name stays `buildroot`, the board tests wait for `buildroot login:`.

**Not included:** colours, a graphical logo, a picture while the kernel starts.

**Done when:** text is on the display during the start, the picture appears
before the login on display and USB, and no kernel lines in the login.

**Result 2026-12-13:** display on after 3.9 s, login after 24 s (26 s before).
Not counting the free space saved little. 6 s went by between the SD card and
cron: every program costs 0.1 s to start, and `ifup` ran at the same time
(S49display and S50crond: 2.9 s alone, 5.8 s next to it). Now the network
starts last and S50crond checks its directories with one call: login after
18.7 s, the WiFi connects after that.

**Pitfall:** the shell runs without an MMU. `tee < fifo &` hangs there, because
the shell stands still until the child has opened the FIFO. Host shells do not
show this; run the tests with `BOARD_SH` set to a hush built with CONFIG_NOMMU.
