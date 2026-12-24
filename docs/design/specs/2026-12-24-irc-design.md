# A small IRC client for the app catalog

**Intent:** chat from the T-Deck, asked for in issue #1. A text browser follows
as a package of its own.

**Goals**
- TLS with a checked certificate, several channels, login with a password.
- Readable and usable with 53 x 23 characters, the keyboard and the trackball.
- Starts whenever a block of 64 KB is free, like the other packages.

**Not goals:** several servers at once, scripts, file transfer, a list of all
users, logs on the card.

**It has failed if** text from others can control the terminal, or if the
password goes out unencrypted.

## Approaches

- *Chosen:* a program of our own on the `libcurl` of the image, which does names,
  TLS and certificates. One C file.
- Irssi: needs glib and OpenSSL, which the image does not have.
- A small one like `kirc`: no TLS, and most of the interface would be new anyway.

## How it works

- `curl_easy_perform()` with `CURLOPT_CONNECT_ONLY`, then `curl_easy_send()` and
  `curl_easy_recv()`. The progress callback keeps the keys alive meanwhile.
- Escape sequences instead of ncurses: the ncurses of the image is the narrow one
  and would break umlauts. Only lines that changed are written.
- 8 KB of text for each of at most 10 windows.
- Joins and leaves of others are not shown, they would fill the display.
- Up and down scroll, because the trackball sends them. With an empty line left
  and right change the window. Older input is on Ctrl+P and Ctrl+N.
- `~/.irc` has the settings, readable only for the user. The first start asks.
- SASL PLAIN, and NickServ where the server has no SASL. Neither without TLS.
- Control characters, colours and direction marks are taken out of all text.

## Checks

- `build/test-irc.py`: the program for the PC in a pseudo terminal against a
  server in the test, also with TLS and a wrong certificate.
- On the T-Deck: 25 starts with the blocks of 128 KB taken, then a real server.
