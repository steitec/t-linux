#!/usr/bin/env python3
"""Take a screenshot of the T-Deck's display and store it as PNG.

    build/screenshot.py shot.png                       over SSH
    build/screenshot.py shot.png --host root@10.0.0.5
    build/screenshot.py shot.png --raw fb0.raw         from "cat /dev/fb0"

Only root can read the display. No packages are needed.
"""
import argparse
import struct
import subprocess
import sys
import zlib

WIDTH, HEIGHT, STATUS = 320, 240, 10
LINE = WIDTH * 2


def png(raw, scale):
    """raw: RGB565; the driver keeps the status line behind the console."""
    if len(raw) != LINE * HEIGHT:
        raise SystemExit(f'expected {LINE * HEIGHT} bytes, got {len(raw)}')
    raw = raw[-LINE * STATUS:] + raw[:-LINE * STATUS]
    rows = bytearray()
    for y in range(HEIGHT):
        row = bytearray(b'\0')
        for (c,) in struct.iter_unpack('<H', raw[y * LINE:(y + 1) * LINE]):
            r, g, b = c >> 11, c >> 5 & 63, c & 31
            row += bytes((r * 255 // 31, g * 255 // 63, b * 255 // 31)) * scale
        rows += row * scale

    def chunk(kind, data):
        return (struct.pack('>I', len(data)) + kind + data +
                struct.pack('>I', zlib.crc32(kind + data)))
    size = struct.pack('>IIBBBBB', WIDTH * scale, HEIGHT * scale, 8, 2, 0, 0, 0)
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', size) +
            chunk(b'IDAT', zlib.compress(bytes(rows), 9)) + chunk(b'IEND', b''))


def main():
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('output')
    p.add_argument('--host', default='root@esp32s3.fritz.box')
    p.add_argument('--raw', help='file with the contents of /dev/fb0')
    p.add_argument('--scale', type=int, default=2)
    args = p.parse_args()
    if args.raw:
        with open(args.raw, 'rb') as f:
            raw = f.read()
    else:
        raw = subprocess.run(['ssh', args.host, 'cat /dev/fb0'],
                             stdout=subprocess.PIPE, check=True).stdout
    with open(args.output, 'wb') as f:
        f.write(png(raw, args.scale))
    print(args.output)


if __name__ == '__main__':
    sys.exit(main())
