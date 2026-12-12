# Statuszeile: Umsetzungsplan

**Ziel:** Uhrzeit, WLAN und Akku in einer festen obersten Displayzeile.
**Spec:** `docs/superpowers/specs/2026-12-12-statuszeile-design.md`
**Ausführung:** direkt in der Sitzung, ein Commit nach dem Test am Gerät.

## Schnittstelle
Sysfs-Datei `/sys/class/graphics/fb0/status`, Modus 0644:
- schreiben: `links\tMitte\trechts`, `~` schaltet grau um, leer = Zeile leeren
- lesen: `on` oder `off` (Display aus); `poll()` meldet jeden Wechsel

## Aufgaben
- [x] **Treiber** (Patch 0076): dts `status-lines = <10>`; `yres` um 10 kleiner,
      die letzten 10 Zeilen des Bildspeichers erscheinen oben. Ohne die
      Eigenschaft ändert sich nichts. Prüfung: Konsole meldet 23 Zeilen.
- [x] **Programm** `programs/statusbar.c`: wartet mit `poll()`, schreibt nur
      Änderungen, schläft bei ausgeschaltetem Display.
      Test `statusbar-test.c` läuft beim Bauen auf dem Host.
- [x] **Skripte**: `display status on|off` (`STATUS` in `/etc/display.conf`,
      Vorgabe on), `/etc/TZ`, `/run/clock-set` nach NTP. Tests in `test-services.py`.
- [x] **Gerät**: Zeile, `vi`, `clear`, Display aus/an, Speicherverbrauch.

## Worauf zu achten ist
- Uhr nach dem Start nur wiederhergestellt: `--:--`, nicht die alte Zeit
- Uhr von Hand mit `date -s` gestellt: Zeit erscheint
- Display war lange aus: beim Wecken sofort die richtige Zeit
- alte `/etc/display.conf` ohne `STATUS`: Zeile ist an
- WLAN verbunden, aber ohne Adresse: grau
