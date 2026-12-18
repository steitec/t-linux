# /etc after an update, and more speed

## /etc after an update

**Why.** "Update" in the web flasher writes firmware, kernel and root image and
leaves `/etc` alone, a partition of its own. WiFi and passwords survive, but the
start scripts and the profile stay those of the version that was installed
first. From 0.1.0 on, for example, programs of `app` would not be in the path.

**Goals.** After an update `/etc` matches the image, without a question and
without losing anything the user changed. It has to work for boards that have
0.1.0 today. No cost worth mentioning on a normal start.

**Not goals.** Updates over WiFi: kernel and root image are executed from the
flash they would have to overwrite. Merging changes inside one file.

**Approaches**

1. *Compare with the factory version at the start* (chosen). The root image has
   the whole factory `/etc` below the mounted one. `etc-update` replaces files
   that still are as they were delivered. init reads the inittab of the image,
   before `/etc` is mounted, so it runs on an old `/etc` too.
2. *Flash a new `/etc` and restore the settings* (`S03keepconfig`). Keeps only
   the files on its list, loses every other change.
3. *Run the start scripts from the root image.* Simple, but nobody could change
   them on the device any more.

**How.** The build writes `/usr/share/t-linux/etc.sums`; `/etc/.t-linux.sums` is
the list of what was delivered last. Equal lists: done, one `cmp`. Otherwise:

| file in `/etc` | what happens |
|---|---|
| as delivered, new version differs | replaced |
| changed by the user | stays, with a message if the new version differs |
| deleted by the user | stays deleted |
| new in the image | added |
| no longer in the image, unchanged | removed |

`passwd`, `shadow` and `group` are never touched. Boards with 0.1.0 have no
list; the image brings that of 0.1.0. Each file is renamed into place and the
list is written last, so a start without power in between is repeated.

## Speed

Linux, its programs and the firmware are executed from the flash, through the
caches of the chip. Measured before anything is changed, then one change at a
time, kept only if the numbers are better:

1. Flash with four data lines (QIO) instead of two. Needs the new boot loader
2. Caches of 32 KB for code and 64 KB for data instead of 16 and 32 KB. Costs
   48 KB of the internal RAM of the WiFi firmware
3. The records of the kernel log take 45 KB for 16 KB of text

Work on core 0 and kernel code in the internal RAM come after that, if the
numbers still ask for it.
