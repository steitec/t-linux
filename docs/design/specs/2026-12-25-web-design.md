# A small text browser for the app catalog

**Intent:** read pages and search from the T-Deck, asked for in issue #1. It
follows `irc` and is built the same way.

**Goals**
- Text, numbered links and simple forms, readable with 53 x 23 characters.
- Everything works with the trackball alone; the keyboard is for typing.
- Long pages, such as those of Wikipedia with 1 MB of HTML.
- Starts whenever a block of 64 KB is free, like the other packages.

**Not goals:** JavaScript, pictures, style sheets, uploads, saving files,
cookies that outlive the program, character sets other than UTF-8 and Latin-1.

**It has failed if** a page can control the terminal or read local files, or if a
password goes out unencrypted without a question.

## Approaches

- *Chosen:* a program of our own on the `libcurl` of the image, one C file.
- Lynx, w3m, links: far more than 64 KB of code in one piece, and libraries the
  image does not have.
- A server that turns pages into text: small, but somebody has to run it, and it
  sees everything that is read.

## How it works

- The HTML is never kept. A parser takes it byte by byte as it arrives and stores
  paragraphs of text with marks for links. The page can be read while it loads.
- Memory comes in blocks of 16 KB, of which there are always some, up to 896 KB.
  A page that needs more is cut, and says so.
- Lines are made when they are drawn, from the paragraph on. There is no table of
  lines, so a new width costs nothing.
- The page before stays until the first byte of the next one is there. Going back
  loads the page again and returns to the same place.
- Links in a page only lead to `http` and `https`. All text goes through one
  filter for control characters just before it is drawn.
- Searches go to DuckDuckGo Lite, which works without JavaScript.
- `~/.web` has the bookmarks, one address and title in a line.

## Checks

- `build/test-web.py`: the program for the PC in a pseudo terminal against a
  server in the test, also with damaged HTML and a wrong certificate.
- On the T-Deck: 25 starts with the blocks of 128 KB taken, then real pages.
