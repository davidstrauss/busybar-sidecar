#!/usr/bin/env python3
"""Turn the preview's PPM/PGM frames into enlarged PNGs that look like the bar.

The front display is drawn as round LEDs on black, the back display as
square OLED pixels.

Usage: to_png.py <in_dir> <out_dir>
"""

import struct
import sys
import zlib
from pathlib import Path

FRONT_PITCH = 12  # screen pixels per LED
FRONT_LED = 9  # LED diameter
BACK_SCALE = 4


def read_pnm(path: Path):
    data = path.read_bytes()
    magic, width, height, _maxval, pixels = data.split(maxsplit=4)
    channels = 3 if magic == b"P6" else 1
    return int(width), int(height), channels, pixels


def write_png(path: Path, width: int, height: int, rows) -> None:
    raw = b"".join(b"\x00" + bytes(row) for row in rows)

    def chunk(kind: bytes, body: bytes) -> bytes:
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 9))
    png += chunk(b"IEND", b"")
    path.write_bytes(png)


def front_png(src: Path, dst: Path) -> None:
    width, height, _, pixels = read_pnm(src)
    out_w, out_h = width * FRONT_PITCH, height * FRONT_PITCH
    radius = FRONT_LED / 2
    rows = []
    for y in range(out_h):
        row = bytearray()
        py, oy = divmod(y, FRONT_PITCH)
        for x in range(out_w):
            px, ox = divmod(x, FRONT_PITCH)
            dx = ox - FRONT_PITCH / 2 + 0.5
            dy = oy - FRONT_PITCH / 2 + 0.5
            if dx * dx + dy * dy <= radius * radius:
                i = (py * width + px) * 3
                r, g, b = pixels[i], pixels[i + 1], pixels[i + 2]
                # An unlit LED is still faintly visible.
                row += bytes((max(r, 18), max(g, 18), max(b, 20)))
            else:
                row += b"\x00\x00\x00"
        rows.append(row)
    write_png(dst, out_w, out_h, rows)


def back_png(src: Path, dst: Path) -> None:
    width, height, _, pixels = read_pnm(src)
    rows = []
    for y in range(height * BACK_SCALE):
        row = bytearray()
        for x in range(width * BACK_SCALE):
            v = pixels[(y // BACK_SCALE) * width + x // BACK_SCALE]
            row += bytes((v, v, v))
        rows.append(row)
    write_png(dst, width * BACK_SCALE, height * BACK_SCALE, rows)


def main() -> None:
    src_dir, out_dir = Path(sys.argv[1]), Path(sys.argv[2])
    for src in sorted(src_dir.glob("*_front.ppm")):
        front_png(src, out_dir / (src.stem + ".png"))
    for src in sorted(src_dir.glob("*_back.pgm")):
        back_png(src, out_dir / (src.stem + ".png"))
    print(f"Wrote PNGs to {out_dir}")


if __name__ == "__main__":
    main()
