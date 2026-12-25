# T-Linux on the LilyGO T-Deck

Linux with display, keyboard, trackball, touch, SD card, battery and speaker of
the T-Deck, and the GPS of the T-Deck Plus. Not supported: LoRa, the microphone,
music.

| | |
|---|---|
| ![The login with picture and status line](docs/t-deck-login.png) | ![The menu](docs/t-deck-menu.png) |

## Install

> [!CAUTION]
> This writes the whole chip: the old firmware, `/etc` and the internal
> `/home` are gone. An SD card is not touched.

The easy way is the [web flasher](https://steitec.github.io/t-linux/) in Chrome,
Edge or Firefox (151 or newer). With esptool:

1. Download `t-linux-vX.Y.Z-full.bin` from the
   [releases](https://github.com/steitec/t-linux/releases), or build it, see
   [build/README.md](build/README.md).
2. Switch the T-Deck off, hold the trackball down, switch it on.
3. Write the image and restart the T-Deck:

```sh
esptool.py --chip esp32s3 -p /dev/ttyACM0 -b 921600 write_flash 0x0 t-linux-vX.Y.Z-full.bin
```

### Update

**Update** in the web flasher keeps your settings and files. With esptool, write
these four files of the release. End T-Linux with `poweroff` first.

```sh
esptool.py --chip esp32s3 -p /dev/ttyACM0 -b 921600 write_flash 0x0 t-linux-vX.Y.Z-bootloader.bin \
    0x10000 t-linux-vX.Y.Z-firmware.bin 0x140000 t-linux-vX.Y.Z-linux.bin 0x540000 t-linux-vX.Y.Z-rootfs.bin
```

The first start after an update brings the files in `/etc` up to date. What you
changed or deleted there stays as it is, and so do WiFi and passwords. The
messages of the start name each file; `cat /run/boot.log` shows them again.

## First start

The start takes about 12 seconds. Three rising tones say that the login is
ready. Log in as `root` with the password `changeme123`. It asks for a new
password and how to log in over the network. If an SD card is in, it also
offers to put `/home` on it, which **erases the card**.

```sh
wifi        # pick a network
```

The line at the top shows the time, WiFi (grey: not connected) and the battery.

## Keys

| Key | Does |
|---|---|
| ALT + key | Ctrl + key, such as ALT+C to stop a program |
| Microphone | Esc |
| SYM + key | the printed symbol |
| SYM + Space | Tab |
| SYM + Backspace | Delete |
| ALT + B | key light: low, high, off |
| ALT + Shift + B | Ctrl+B |

SYM and Shift together give what is not printed on the keys:

| q | w | e | r | t | y | u | i | o | p | g | h | j | k |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| `~` | `\|` | `^` | `%` | `[` | `]` | `=` | `<` | `>` | `&` | `\` | `{` | `}` | `` ` `` |

### Trackball

| | |
|---|---|
| roll | arrow keys |
| click | Enter |
| hold for a second | the menu |
| hold + key | Ctrl + key |
| hold + Space | Tab |
| hold + Backspace | Esc |
| click while the screen is off | switches it on, nothing else |

### Firmware of the keyboard

The keyboard has a chip of its own. T-Linux finds out what runs on it:

- [T-Keyboard](https://github.com/steitec/t-keyboard) and LilyGO's firmware
  since June 2025: everything works.
- LilyGO's older firmware, also the one from the factory: it only sends
  characters. ALT+C works; for Ctrl, Tab and Esc hold the trackball. The
  microphone key does nothing, keys do not repeat, and ALT+B only switches
  the light on and off.

`dmesg | grep tdeck-kbd` shows which one it is; with LilyGO's after the first
key.

## Menu

Hold the trackball for a second, in any program. Somebody has to be logged in
on the display. Tap a tile, or roll and click. Esc goes back. Holding again
closes the menu, and so do 30 seconds without input.

| Tile | Values |
|---|---|
| WiFi | on, off; Bluetooth goes with it. `...` while it is switching |
| Screen off | after 1, 3, 5, 10 minutes, or never |
| Brightness | 4, 8, 12, 16 |
| Key light | off, low, high |
| Beep | off, low, high |
| Programs | one at a time; the menu also opens over it |
| Power off | asks first |

For programs of your own:

```sh
cp /usr/share/t-linux/menu.conf /etc/menu.conf
nano /etc/menu.conf
```

One `Name=command` per line, up to seven. They run as the user who is logged in
on the display.

## Commands

| Command | Does |
|---|---|
| `wifi` | pick a network; `wifi off`, `wifi on`, `wifi status` |
| `display` | show the settings; `display help` lists the rest |
| `display timeout 5` | screen off after 5 minutes, 0 is never |
| `display status off` | no line at the top |
| `battery` | level and voltage, while charging only the voltage |
| `beep` | a tone; `beep 880 200` is 880 Hz for 200 ms |
| `beep error` | two low tones, for scripts: `my-script \|\| beep error` |
| `beep ready` | the three tones of the start |
| `beep volume low` | or `off`, `high`; also for the tones of the start |
| `gps` | position, speed and time, see below |
| `sd` | state of the SD card |
| `sd eject` | before taking it out |
| `sd setup` | puts `/home` on the card, **erases it** |
| `poweroff` | off; a click on the trackball starts it again |
| `cat /usr/share/t-linux/version` | the version of T-Linux; also in the picture above the login |
| `app` | more programs over WiFi, see below |
| `bootlog verbose` | kernel messages on the console after the start too |

The settings are kept over a restart.

### More programs

`app` installs small programs over WiFi, without flashing:

| Command | Does |
|---|---|
| `app search` | what there is; `app search file` looks in names and descriptions |
| `app install nnn` | installs it, or brings it to the newest version |
| `app list` | what is installed, and whether there is something newer |
| `app remove nnn` | removes it |

`install` and `remove` need `root`, everybody can run the programs. After the
first one log in again, then the name is enough. They are in `/home/apps` and
survive an update. Each one takes its code from the RAM; when there is too
little, close something else first.

### Chat

`app install irc` brings a small IRC client. The first start asks for server,
name, password and channels; `irc setup` asks again. The settings are in `~/.irc`.
The connection is encrypted, and the date has to be right for that.

| Key or command | Does |
|---|---|
| roll up, down | scrolls |
| roll left, right | the next window, while nothing is typed |
| SYM + Space (Tab) | goes to the window with news, or completes a name |
| ALT + P, ALT + N | older and newer input |
| `/join #channel`, `/close` | enters and leaves a channel |
| `/msg name text` | a message to one person |
| `/help`, `/quit` | all commands, the end |

### Web

`app install web` brings a small text browser. `web` shows a search and the kept
pages, `web example.com` opens a page, `web "some words"` searches.

| Key | Does |
|---|---|
| roll up, down | scrolls |
| roll left, right | the link before, the next link or field |
| click | opens the link, fills the field |
| a number, then Enter | the link with that number |
| Space, `-` | a page down, up |
| `b` or Backspace | back |
| `g` | an address, or words to search for |
| `/`, `n` | finds on the page, again |
| `h` | the next heading, past the menus of a page |
| `m`, `s` | keeps the page, shows the kept ones |
| `?`, `q` | all keys, the end |

There are no pictures and no JavaScript, so some sites stay empty. "open" at the
bottom means that the connection is not encrypted. Very long pages are cut when
the memory is full. `web -d example.com` prints the text of a page, for scripts.

### GPS

The T-Deck Plus has a GPS receiver. Put it under the open sky, the display up, and
let it lie still: the first position can take up to 10 minutes. Inside a house
there is often none.

| Command | Does |
|---|---|
| `gps` | position, altitude, speed, satellites and time; `q` ends it. Also in the menu under Programs |
| `gps position` | waits up to 5 minutes for a position and prints it, for scripts: latitude, longitude, altitude in meters. `gps position 600` waits longer |
| `gps time` | sets the clock without a network, as `root` |
| `gps raw` | what the receiver says (NMEA) |

South and west are negative. One program at a time can use the receiver.

### SD card

The card has to be FAT, not exFAT; it appears as `/media`. `sd setup` divides
it: a FAT part for `/media`, the rest for `/home`. With `/home` on the card
switch the T-Deck off before you take it out.

## Screenshots

On a computer with Python and SSH, from this repository:

```sh
build/screenshot.py shot.png --host root@192.168.1.50
```

SSH has to be on (`remote-login ssh`), and it has to be `root`: nobody else may
read the display.

## When something does not work

- **A program from `app` ends with `Segmentation fault`:** there was no memory
  in one piece. Close other programs; if that does not help, restart.
- **The start:** `/run/boot.log` has what the start scripts said, `dmesg` the
  messages of the kernel.
- **The menu does not open:** log in on the display first. A login over SSH
  does not count.
- **No beep:** `beep volume` may say `off`.
- Everything that is not about the T-Deck: [TROUBLESHOOTING.md](TROUBLESHOOTING.md)
  and [Linux-on-esp32-S3](https://github.com/paulneja/Linux-on-esp32-S3).
