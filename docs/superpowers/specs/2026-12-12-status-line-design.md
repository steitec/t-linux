# Status line on the T-Deck

**Purpose:** see time, WiFi and battery without typing a command, as in T-Boot.

**Display:** time on the left (`--:--` without a valid time), `T-Linux` in the
centre, on the right `WiFi` (grey without a connection) and the battery in
percent. While charging it says `charging` instead of the percentage, because
the charging voltage distorts the value.

**Approaches**
- *Chosen:* the display driver (fbtft) reserves a text line at the top, the
  console has 23 instead of 24 lines. Programs cannot overwrite the line.
- A script writes to the console: simpler, but `vi` and `clear` erase it.
- `tmux`/`screen`: too much memory, only there after the login.

**Implementation**
- A small background program supplies the text, sends only changes and pauses
  while the display is off.
- `display status on|off` switches the line; with `off` it stays empty.
- Time zone from T-Boot (`CET-1CEST,M3.5.0,M10.5.0/3`) system-wide in `/etc/TZ`.

**Not included:** enlarging the console at run time, icons, touch.

**Constraints:** little RAM (NOMMU), `/etc` is jffs2 over the cramfs, other
displays of the fbtft driver stay unchanged.
