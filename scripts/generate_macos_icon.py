#!/usr/bin/env python3
"""Generate the macOS ICNS and transparent runtime PNG from the AEME SVGs."""
from pathlib import Path
import platform
import subprocess
import tempfile

from render_aeme_icon import ROOT, render_icon


def main():
    if platform.system() != "Darwin":
        raise SystemExit("Regenerating the ICNS requires macOS iconutil.")
    images = ROOT / "images"
    rendered = {size: render_icon(size) for size in (16, 32, 64, 128, 256, 512, 1024)}
    with tempfile.TemporaryDirectory(prefix="stp-icon-") as temporary:
        iconset = Path(temporary) / "AEME.iconset"
        iconset.mkdir()
        for size in (16, 32, 128, 256, 512):
            for scale in (1, 2):
                suffix = "@2x" if scale == 2 else ""
                output = iconset / f"icon_{size}x{size}{suffix}.png"
                output.write_bytes(rendered[size * scale])
        icns = Path(temporary) / "stpviewer-aeme.icns"
        subprocess.run(["/usr/bin/iconutil", "-c", "icns", "-o", str(icns), str(iconset)], check=True)
        (images / icns.name).write_bytes(icns.read_bytes())
        (images / "stpviewer-aeme.png").write_bytes(rendered[1024])
    print(images / "stpviewer-aeme.icns")
    print(images / "stpviewer-aeme.png")


if __name__ == "__main__":
    main()
