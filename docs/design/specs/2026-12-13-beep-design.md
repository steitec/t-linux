# Beep on the T-Deck

**Intent:** a short tone for errors and the like, easy to use from scripts.
Nothing else: no music, no microphone.

**Approaches**
- *Chosen:* an input driver with `EV_SND`, as the PC speaker has. Three channels
  of the LED PWM make the signals of the amplifier with a constant sample, a
  timer turns its sign around. No DMA, no ALSA, and the bell of the console
  works by itself.
- The same with the I2S unit and its register for constant data: tried, silent
  in every mode.
- ALSA: music and the usual programs, but a DMA driver, much more memory and
  the WiFi firmware on the same DMA unit.
- A program without a driver: smaller, but no bell on the console.

**Parts**
1. *Driver* `tdeck-beep`: MAX98357A, BCLK 7, LRC 5, DIN 6. 16 kHz, 16 bits.
   `volume` in sysfs, 0 to 8 in steps of 6 dB. Clock off between the tones.
2. *Command* `beep [HZ [MS]]`, `beep error` (two low tones); for every user,
   also over SSH. `beep volume off|low|high`, kept over a restart.
3. *Menu:* an eighth tile "Beep" with off, low (4), high (8); plays the new volume.

**Decided with the user:** a short high tone when the login is ready.

**Calls made here:** low at first; nothing else beeps on its own, except
programs that ring the bell of the console. Off is off for the start too.

**Checks:** host tests for script and menu. On the device: sound, both volumes,
silence between tones, start time.

**Changed on 2026-12-25:** the timer that turned the sign around came late while
the system was busy (332 of 628 times at the start, up to 442 us with 208 us
between them), and the tone sounded like a modem. The remote control unit (RMT)
now repeats a sine from its own memory, still without DMA and ALSA. The start
plays three rising tones instead of one high one.

**Order:** driver first and listened to, then command and menu.
