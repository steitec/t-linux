# Touch and settings menu on the T-Deck

**Intent:** change settings and start programs on the device itself, by finger
or trackball, without typing commands.

**Goals**
- Holding the trackball button for about 1 s opens a menu, in any program.
- Tiles of finger size: tap, or roll and click.
- WiFi on/off, screen-off time, brightness, key light, programs, power off.
- Closing it brings back the screen exactly as it was.

**Not included:** a graphical desktop, gestures, scrolling back in the shell,
entering WiFi passwords (`wifi` does that), LoRa and audio.

**Must not happen:** settings changed without a login; noticeable memory or
CPU use while the menu is closed; a lost Enter on a short click.

**Constraints:** NOMMU, about 2.5 MB free after the login, 53x23 characters.
A text line is 10 pixels high, a finger needs about 5 lines. Free in the flash:
1.0 MB kernel, 1.2 MB rootfs.

**Approaches**
- *Chosen:* a small C program on a console of its own (tty2). Opens over any
  program, cheap, looks like text.
- Shell script: only at the prompt, 0.1 s for every program it starts.
- Graphical (LVGL): nicest, but much more work and memory.

**Decided with the user:** short click stays Enter, long press opens the menu;
program on its own console.

**Parts**
1. *Touch:* the `goodix` driver of the kernel for the GT911, on the I2C bus of
   the keyboard, interrupt on GPIO 16, address 0x5d or 0x14. Alignment as in
   T-Boot: x = raw y, y = 239 - raw x. Events through `evdev`.
2. *Trackball:* Enter is sent when the button is released. After 1 s the driver
   sends KEY_MENU instead. With the display off a click only wakes it.
3. *Menu* (`tmenu`): waits without using the CPU until KEY_MENU arrives, shows
   tty2, returns to the previous console when closed. Trackball and keyboard
   reach it as keys of its console. Closes after 30 s without input.
4. *Settings* are made with the existing commands `wifi`, `display`, `poweroff`.
   A tap goes to the next value: screen off 1, 3, 5, 10 min, never; brightness
   4, 8, 12, 16; key light off, low, high. Power off asks first.
5. *Programs* come from `/etc/menu.conf`, one `Name=command` per line. They run
   on tty3 as the user who is logged in on the display, one at a time, then the
   menu is back. Holding the trackball opens the menu over them too. Without
   the file `/usr/share/t-linux/menu.conf` is used: top, nano, MicroPython,
   shell.

**Calls made here**
- The menu opens only while somebody is logged in on the display. Whoever that
  is may use all the settings, also without being root.
- Touch does not wake the display, as in T-Boot, but a touch while it is on
  counts as activity.
- WiFi on/off takes seconds: the tile shows `...` and the menu stays usable.

**Checks:** host tests for layout, hit areas, config file and the choice of
values; scripts with the NOMMU hush. On the device: alignment in all corners,
long and short click, menu over `vi`, program start and return, login rule,
free memory before and after, start time.

**Order:** touch driver first and tested alone, then long press, then the menu.
