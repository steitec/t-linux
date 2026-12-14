# App catalog: implementation plan

**Goal:** `app search|install|remove|list` on the T-Deck, with `lua`, `ncdu` and
`nnn` as the first packages.
**Spec:** `docs/design/specs/2026-12-13-app-catalog-design.md`
**Execution:** in one session, test first. Nothing is published and no commit is
pushed without a go from the user.

## Global constraints

- `app` is POSIX sh for BusyBox hush without MMU; no bashisms, no `local`.
- Everything is English. Output fits 53 columns.
- Packages: `-Os`, stack 61440, segments of at most 64 KB (was 256, see the spec), libraries only from
  the image, no long hardware loops, 25 of 25 starts on the device.
- `index.txt`: `#t-linux-apps 1`, then
  `name version t-linux size ram sha256 file description`, separated by tabs.
- Names: `[a-z0-9][a-z0-9+-]*`. Files: `[A-Za-z0-9.+_-]*`.

## Files

| File | Does |
|---|---|
| overlay `usr/bin/app` | the command |
| overlay `etc/profile.d/apps.sh` | `/home/apps/bin` at the end of `PATH` |
| `build/test-app.py` | host tests of the command, with a local web server |
| `apps/env.sh` | compiler settings for all packages, runs in the container |
| `apps/NAME/app.conf`, `build.sh`, patches | one package |
| `build/build-apps.sh` | sources, container, calls the next one |
| `build/app_packages.py` | checks a package, writes archive and `index.txt` |
| `build/test-app-packages.py` | its host tests |
| `build/publish-apps.sh` | `apps/` on `gh-pages` |
| `build/publish-web-flasher.sh` | leaves `apps/` alone |
| `build/test-publish.py` | both publish scripts against a local repository |

## Task 1: the command

`app` with the variables `APP_URL` (default
`https://steitec.github.io/t-linux/apps`) and the fixed directory `/home/apps`.

- [x] Tests in `build/test-app.py`, a real HTTP server on localhost:
  - search: all, by name, by description, nothing found; only 53 columns
  - install: files, links, `.app` with the index line, readable for all in spite
    of umask 077, writes `/etc/profile.d/apps.sh` if missing, not if there
  - install again: "already installed"; newer version replaces it, old links gone
  - remove: directory and links gone, other apps untouched; unknown name
  - nothing changes after: wrong checksum, missing archive, broken archive, no
    server, full card, clash with the system, clash with another app
  - refused: no root, unknown format, newer T-Linux needed, names like `../x`
  - warns about little RAM, installs anyway
  - list: installed, newer version available, and without a connection
- [x] See them fail, write `app`, see them pass with `sh` and with
      `BOARD_SH=build-output/tools/hush-nommu` (link named `sh`).

## Task 2: the packages

`app_packages.py pack --tree DIR --conf app.conf --libs FILE --out DIR` and
`app_packages.py index --out DIR`; functions `check(tree, libs) -> [problem]`,
`pack(tree, name, conf, out) -> Path`, `write_index(out)`. Archives are the same
bytes for the same input.

- [x] Tests: foreign library, segment over 64 KB, stack not 61440, long loop, no
      licence, no `bin/`; same archive twice; `index.txt` accepted by `app`.
- [x] `apps/lua`, `apps/ncdu` (limit of columns 60 to 50), `apps/nnn` (`vfork`,
      no inotify, narrow ncurses, `musl-fts`), from the trial builds.
- [x] `build/build-apps.sh BUILD OUT [NAME...]`.

## Task 3: publishing

- [x] Tests with a local bare repository: the flasher keeps `apps/`, the apps
      keep the flasher, a wrong checksum publishes nothing.
- [x] `publish-apps.sh OUT`, change of `publish-web-flasher.sh`.

## Task 4: on the T-Deck

- [x] `app` in `/home` for the test, catalog from the PC over HTTP.
- [x] All three: install, 25 starts with interface, as root and as a normal
      user, remove. Then flash a rootfs with `app` and once more after a restart.

## Task 5: documents

- [x] `T-DECK.md`, `DEVELOPMENT.md`, `CHANGELOG.md`, checks in `image.yml`.
      Wiki and publishing only after a go.

## Review focus

- Power fails between the two renames of an update: the next `app` puts the old
  version back.
- A login page of a hotel WiFi instead of the list: an understandable message.
- `app install` twice at the same time: the second one refuses.
- `/home` without a card, in the flash: works the same, with less space.
- The shell that installed the first app does not have the new `PATH` yet: the
  message names the whole path.
