# T-Linux

[![Checks](https://github.com/steitec/t-linux/actions/workflows/image.yml/badge.svg?branch=main)](https://github.com/steitec/t-linux/actions/workflows/image.yml)
[![License](https://img.shields.io/badge/license-GPL--3.0-blue)](LICENSE)
[![Hardware](https://img.shields.io/badge/hardware-LilyGO%20T--Deck-blue)](https://lilygo.cc/products/t-deck)
[![ESP32-S3](https://img.shields.io/badge/chip-ESP32--S3-orange)](https://www.espressif.com/en/products/socs/esp32-s3)
[![Linux](https://img.shields.io/badge/linux-7.2.4-ffcc33?logo=linux&logoColor=white)](https://kernel.org)
[![Status](https://img.shields.io/badge/status-tested%20on%20device-brightgreen)](T-DECK.md)
[![Version](https://img.shields.io/badge/version-0.3.0-teal)](https://github.com/steitec/t-linux/releases)
[![Downloads](https://img.shields.io/github/downloads/steitec/t-linux/total)](https://github.com/steitec/t-linux/releases)
[![Web flasher](https://img.shields.io/badge/install-web%20flasher-5DB0A8)](https://steitec.github.io/t-linux/)
[![Wiki](https://img.shields.io/badge/docs-wiki-informational)](https://github.com/steitec/t-linux/wiki)

Linux for the [LilyGO T-Deck](https://lilygo.cc/products/t-deck). It runs
natively on the ESP32-S3, without an emulator, and uses the display, keyboard,
trackball, touchscreen, SD card, battery and speaker of the T-Deck.

<p align="center">
  <img src="docs/t-deck-boot.gif" width="420" alt="T-Linux starts on the T-Deck: kernel messages, start scripts, the login, then a few commands">
</p>
<p align="center"><sub>The start, twice as fast as on the device. The T-Deck is drawn, its messages
are from a real start.</sub></p>

## What you get

- Linux 7.2.4 with Bash, MicroPython, nano, GNU Make, curl, SSH and cron
- A login about 12 seconds after switching on, with the messages of the start
  on the display
- A status line with time, WiFi and battery
- A menu for settings and programs, by touch or trackball
- All keys a shell needs: Ctrl, Tab, Esc, arrows and the missing symbols
- `/home` on the SD card, if you like
- Screen off after a while, and `poweroff` with a click to wake it up
- `beep` for your scripts
- `gps` shows position, speed and time on a T-Deck Plus

Not supported: LoRa, the microphone, music.

## Get started

Open the **[web flasher](https://steitec.github.io/t-linux/)** in Chrome, Edge or Firefox (151 or newer)
on a desktop computer and click **Install T-Linux**. This replaces everything in
the flash of the T-Deck; an SD card is not touched. The images are also on the
[releases](https://github.com/steitec/t-linux/releases) page.

Then follow [T-DECK.md](T-DECK.md): first start, keys, menu and commands.

### Build it yourself

This needs Linux with Docker, about 25 GB of free space and one to two hours:

```sh
git clone https://github.com/steitec/t-linux.git
cd t-linux
build/reproduce.sh
```

## Good to know

- The chip has 8 MB of RAM and no MMU. Programs are not protected from each
  other: run only what you trust. Several large programs at once can run out of
  memory.
- Programs have to be built for this system (Xtensa, FDPIC). Binaries from
  other Linux systems do not run.
- The password is `changeme123` until the first login asks for a new one.
  SSH and Telnet are off until you choose one. See [SECURITY.md](SECURITY.md).

## Documentation

| File | What it covers |
|---|---|
| [T-DECK.md](T-DECK.md) | install, keys, menu, commands |
| [ARCHITECTURE.md](ARCHITECTURE.md) | how the chip is shared, the boot, the flash layout |
| [build/README.md](build/README.md) | the build and the tests |
| [DEVELOPMENT.md](DEVELOPMENT.md) | patches, sources, past incidents |
| [docs/design/](docs/design/) | why the T-Deck parts are the way they are |
| [TROUBLESHOOTING.md](TROUBLESHOOTING.md) | when something does not work |
| [CHANGELOG.md](CHANGELOG.md) | the versions of T-Linux |
| [CHANGELOG-BASE.md](CHANGELOG-BASE.md) | the versions of Linux-on-esp32-S3 before it |
| [Wiki](https://github.com/steitec/t-linux/wiki) | the manual in single pages |

The T-Deck drivers are kernel patches 0063 to 0091 in
[`new-files/board/espressif/esp32s3/patches/linux/`](new-files/board/espressif/esp32s3/patches/linux/).

## Credits and license

T-Linux is built on [Linux-on-esp32-S3](https://github.com/paulneja/Linux-on-esp32-S3)
by [paulneja](https://github.com/paulneja), who did most of the work you find
here: the history of this repository has all of it. If T-Linux is useful to
you, [support that project](https://donation.streamiverse.io/paulneja).

That in turn stands on the Xtensa Linux, Buildroot and esp-hosted work of
[jcmvbkbc](https://github.com/jcmvbkbc) (Max Filippov), and on Espressif's
firmware. See [NOTICE](NOTICE) and [THANKS.md](THANKS.md).

The project is under the **GPLv3** ([LICENSE](LICENSE)), the kernel code under
the GPL-2.0. LilyGO is not involved in it.
