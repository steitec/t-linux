# Statuszeile auf dem T-Deck

**Zweck:** Uhrzeit, WLAN und Akku sehen, ohne einen Befehl einzugeben, wie in T-Boot.

**Anzeige:** links Uhrzeit (`--:--` ohne gültige Zeit), Mitte `T-Linux`, rechts
`WLAN` (grau ohne Verbindung) und Akku in Prozent. Beim Laden `lädt` statt
Prozent, weil die Ladespannung den Wert verfälscht.

**Ansätze**
- *Gewählt:* Der Display-Treiber (fbtft) reserviert oben eine Textzeile, die
  Konsole hat 23 statt 24 Zeilen. Programme können die Zeile nicht überschreiben.
- Skript schreibt in die Konsole: einfacher, aber `vi` und `clear` löschen sie.
- `tmux`/`screen`: zu viel Speicher, erst nach der Anmeldung da.

**Umsetzung**
- Ein kleines Hintergrundprogramm liefert den Text, sendet nur Änderungen und
  pausiert bei ausgeschaltetem Display.
- `display status on|off` schaltet die Anzeige; bei `off` bleibt die Zeile leer.
- Zeitzone aus T-Boot (`CET-1CEST,M3.5.0,M10.5.0/3`) systemweit in `/etc/TZ`.

**Nicht dabei:** Konsole im Betrieb vergrößern, Symbole, Antippen.

**Randbedingungen:** wenig RAM (NOMMU), `/etc` ist jffs2 über dem cramfs, andere
Displays des fbtft-Treibers bleiben unverändert.
