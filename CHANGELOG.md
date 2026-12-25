# Changelog

The versions of T-Linux. What came before is in
[CHANGELOG-BASE.md](CHANGELOG-BASE.md).

## 0.3.0 - 2026-12-25

- New for `app`: `web`, a small text browser with links, forms and a search. It
  runs on 0.2.0, better on 0.2.1
- 280 KB more free memory: the kernel kept buffers for filesystems that T-Linux
  does not have. With many programs at once, far fewer fail to start
- The picture above the login shows the 16 colors of the console
- Three rising tones say that the login is ready, also as `beep ready`
- Fixed: tones sounded like a modem while the system was busy, above all at the
  start. The chip now plays them without the CPU, as a sine. `beep` takes 100 to
  5000 Hz

## 0.2.1 - 2026-12-25

- New for `app`: `irc`, a small chat client with TLS. It runs on 0.2.0
- Fixed: programs from `app`, and all others in `/home` or `/tmp`, crashed now and
  then or did not find their libraries. The kernel did not write back the caches
  after it had loaded them

## 0.2.0 - 2026-12-18

- New: `app` installs programs over WiFi. The first ones are `lua`, `ncdu` and
  the file manager `nnn`
- New: `gps` shows position, speed and time on a T-Deck Plus, and sets the clock
  without a network
- Fixed: `curl` hung on sites with an RSA certificate, GitHub Pages among them
- Fixed: `curl` needs less memory in one piece
- Fixed: a kernel message about memory was printed into the middle of a running
  program. It is in `dmesg` only now
- Fixed: logging in and `bash` failed when memory was short. `bash` does
  without blocks of 128 KB now
- Fixed: functions of `bash` that call themselves too often overwrote the memory of
  others. They end with an error now
- Faster: the flash is read over four lines instead of two, and the caches of the
  chip have twice the size. The login is ready after about 12 seconds instead of
  17, programs start in a little more than half the time, loops in `bash` run
  three to seven times as fast
- An update brings the start scripts and other files in `/etc` up to date, and
  leaves alone what you changed there
- The kernel log takes 25 KB less memory
- Fixed: when memory ran out, the kernel ended the program that renews the address,
  and the WiFi could be lost later
- Fixed: the T-Deck could stand still when memory ran out, for example with six
  logins over SSH at once
- SSH: four sessions at the same time, one more is turned away. A connection that
  does not log in is closed after 2 minutes instead of 5
- `app` tries again when memory is short, and says so if that was the reason

## 0.1.0 - 2026-12-13

The first version: Linux-on-esp32-S3 0.9.1, made for the LilyGO T-Deck.

### Display

- Console with 53 x 23 characters, login on the display
- Kernel messages and start scripts are visible during the start, then a picture
  above the login
- Status line with time, WiFi and battery
- Brightness in 16 steps; the screen goes off after a while and a click on the
  trackball switches it on again

### Keyboard, trackball, touch

- Keyboard with Ctrl, Esc, Tab, Delete and the symbols that are not printed on
  it. Works with T-Keyboard and with LilyGO's firmware, old and new
- Key light: ALT+B, switches off together with the screen
- Trackball: arrow keys and Enter. Held it opens the menu, together with a key
  it is Ctrl, Tab or Esc
- Touchscreen, used by the menu

### Menu

- WiFi, screen, brightness, key light, beep, power off
- Starts programs; the list can be changed in `/etc/menu.conf`

### Sound

- `beep` for scripts, the bell of the console and the end of the start, in two
  volumes

### SD card

- Cards with FAT appear as `/media` by themselves
- `sd setup` puts `/home` on the card

### Power

- Level and voltage of the battery: `battery`
- `poweroff` is deep sleep; a click on the trackball starts the T-Deck again
- `wifi off` switches the radio off, WiFi and Bluetooth

### System

- Login 7 seconds earlier than in the first builds for the T-Deck, after about
  19 seconds
- Fixed: programs did not start any more once files in the cache had filled the
  memory
- The time zone is Central Europe from the start

### On the computer

- `build/screenshot.py` takes pictures of the display over SSH
- Manual, wiki, and all documents in English
- Removed: ready-made images and scripts for other boards, the experiments with
  Neovim and CPython
