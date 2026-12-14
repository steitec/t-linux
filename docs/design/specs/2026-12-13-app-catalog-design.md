# App catalog for the T-Deck

**Intent:** get command line programs onto a T-Deck over WiFi, one at a time,
without flashing. The packages are built and checked by the maintainer only.

**Goals**
- `app search`, `app install` and `app remove` work over SSH and on the display.
- Everything in the catalog starts reliably on a T-Deck with 8 MB.
- It costs nothing to run: static files on GitHub Pages.

**Not goals:** packages from other people, dependencies between packages,
entries in the menu, a graphical shop, large programs.

**It has failed if** an installed program hides a command of the system, if a
broken download leaves half a program behind, or if a program is in the list
that does not start.

## Constraints

- `/` is read-only. Programs under `/home` are copied into the RAM, each segment
  in one piece, so only small ones fit. A library of 370 KB did not.
- Programs have to be built with the toolchain of the image. Shared libraries
  can come only from the image; anything else is in the package.
- `/home` is mounted `nosuid` and can be on the SD card or in the flash.
- An update with the web flasher does not write `/etc`.
- The T-Deck has no clock of its own; with a wrong date HTTPS fails.

## Approaches

- *Chosen by the user:* single packages below `/home`, installed by a shell
  script with the curl, tar and sha256sum that are there. Only small programs.
- One bundle in its own flash partition, run from the flash like the system.
  Larger programs, but kernel work, not tried, about 1.2 MB free, and every
  change writes all of it. Can be added later.
- `opkg`: takes flash and RAM itself, for dependencies that do not exist here.

## The command

| Command | Does |
|---|---|
| `app search [WORD]` | lists the catalog, or what matches in name or description |
| `app install NAME` | installs it, or brings it to the newest version |
| `app remove NAME` | removes it |
| `app list` | what is installed, and whether there is a newer version; works offline without the latter |

```
# app search
NAME       VERSION  SIZE  RAM   ABOUT
ncdu       1.20     60K   300K  what fills the card
# app install ncdu
Loading ncdu 1.20 ... checksum ok
Installed. Start it with: ncdu
```

The line fits the 53 columns of the display; a long description is cut there.
The entries above are only an example.

`install` and `remove` need root, `search` and `list` do not. Every user can run
what is installed.

**Where things go**

```
/home/apps/NAME/        the package: bin/, share/, and .app with its index line
/home/apps/bin/COMMAND  links to NAME/bin/COMMAND
```

`/home/apps/bin` is last in `PATH`, so it can never hide a command of the
system. `app install` refuses a command that the system or another app has.
`/etc/profile.d/apps.sh` sets the path; the overlay has it, and `app install`
writes it if it is missing, for systems that were updated.

**Installing:** load the list, check the required T-Linux version and the free
space, load the archive to `/home/apps/.new`, compare SHA-256, unpack there,
then swap the directory and set the links. A failure before the swap changes
nothing. Leftovers of `.new` are removed at the next start of `app`. If less RAM
is free than the program needs, `app` says so and installs it anyway.

**Messages** say what to do: no WiFi, date not set, unknown name, card full,
checksum wrong.

## The catalog

`https://steitec.github.io/t-linux/apps/`, next to the web flasher. `APP_URL`
changes the address, for tests.

`index.txt`: the first line is `#t-linux-apps 1`, the number of the format; `app`
refuses another one. Then one line per package, separated by tabs:

```
name  version  t-linux  size  ram  sha256  file  description
```

`t-linux` is the oldest version of T-Linux it runs on, `size` the archive in
bytes, `ram` the measured need in KB. `file` is `name-version.tar.gz`.

HTTPS proves that the list comes from GitHub. The checksum finds broken
downloads; it does not help if the GitHub account itself is taken over. A
signature would, and is left out for now.

## Building and publishing

- `apps/NAME/` in the repository: `app.conf` (version, address and checksum of
  the source, description, measured RAM, licence) and `build.sh`.
- `build/build-apps.sh [NAME]` builds in the container of the image and makes
  the archives and `index.txt`. It refuses a program that needs a library the
  image does not have, one with more than 64 KB of code or data in one piece, a stack
  other than 60 KB, and one that `check_long_loops.py` complains about.
  The archive contains the licence.
- `build/publish-apps.sh` puts them into `apps/` on `gh-pages`.
- `build/publish-web-flasher.sh` now empties the whole branch. It has to leave
  `apps/` alone.

## The first packages

Rule: a program goes in only if it starts 25 times out of 25 from the card and
does its work. Measured on 2026-12-13, built with `-Os`:

| Program | Code in one piece | Starts | |
|---|---|---|---|
| `lua` 5.4.7 | five parts | 25 of 25 | in; about 300 KB of RAM; pipes and other programs work |
| `ncdu` 1.20 | two parts | 25 of 25 | in; about 400 KB of RAM; wants more columns than the display has, works at 53 x 23 with a smaller limit |
| `nnn` 5.3 | three parts | 25 of 25 | in; file manager, about 450 KB of RAM; help, editor, copy and delete work at 53 x 23 |
| `calcurse` 4.8.1 | 244 KB | 25 of 25 without its interface | out: the interface takes all the memory and crashes |
| `rsync` 3.3.0 | 411 KB | - | out: too large |
| `jq` 1.7.1 | 308 KB | 0 of 25 | out: needs a free block of 512 KB |

The limit is 64 KB in one piece, for code and for data, since the kernel takes a
block of the next power of two. Blocks of 64 KB are what the programs of the
system need as well. Larger ones are a matter of luck: with 128 KB the packages
started 25 times out of 25 after a restart, and `nnn` crashed on the display
three minutes later. So the programs are split. Each library in `lib/` of a
package is loaded for itself. `apps/split_asm.py` does it for `nnn`, which is
one large C file; it also has four contexts instead of eight now, for the data.

The test that counts: a little program takes all free blocks of 128 KB, then the
package is started 25 times.

| | in one piece | split |
|---|---|---|
| `nnn` | 0 of 25 | 25 of 25 |
| `ncdu` | 0 of 25 | 25 of 25 |
| `lua` | - | 24 of 25 |

`CONFIG_PAGE_BLOCK_MAX_ORDER=5` in the kernel made no difference that could be
measured and is not used.

`-Oz` with `-flto` is no way to get smaller: `lua` and `jq`
crashed or calculated wrong with it, so packages are built with `-Os`.

What else packages need:

- A stack of 60 KB instead of 64. The kernel adds a page, and 68 KB need a block
  of 128 KB that is often not there.
- `vfork()` instead of `fork()` where another program is started; `fork()` would
  copy the whole program first. `nnn` gets a patch for it.
- The image has no `inotify`, no `fts`, and only the narrow ncurses. `nnn` is
  built without the first, with `musl-fts` linked in, and with a small header
  for the three wide functions it uses. Names with umlauts do not look right.
- A start counts only with the interface shown, not with `--version`.

## Calls made here

- The names of the directories, the format of the list, and the candidates.
- `app install` is also the update; there is no command that updates everything.
- Something new, so by the rules the next version is 0.2.0 instead of 0.1.1.

## Checks

- Host tests like those of the other scripts, also under hush: search, install,
  update, remove, wrong checksum, interrupted download, full card, name clash,
  no root, unknown format.
- Host test that publishing the web flasher keeps `apps/`.
- On the T-Deck: install, run and remove over SSH and on the display, as root
  and as a normal user, and once more after a restart.

## Order

1. Measure the candidates: done, see above.
2. `app` and its tests against a local web server.
3. Building and publishing, the web flasher script.
4. Manual, wiki, changelog. Publish the catalog only after a go from the user.
