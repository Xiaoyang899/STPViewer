#!/usr/bin/env python3
"""Generate the Windows ICO directly from the AEME SVGs."""
import struct

from render_aeme_icon import ROOT, render_icon

SIZES = (16, 24, 32, 48, 64, 128, 256)


def main():
    images = [render_icon(size) for size in SIZES]
    offset = 6 + 16 * len(images)
    entries = []
    for size, png in zip(SIZES, images):
        entries.append(struct.pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32, len(png), offset))
        offset += len(png)
    destination = ROOT / "images/stpviewer-aeme.ico"
    destination.write_bytes(struct.pack("<HHH", 0, 1, len(images)) + b"".join(entries) + b"".join(images))
    print(destination)


if __name__ == "__main__":
    main()
