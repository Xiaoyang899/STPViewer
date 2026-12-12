"""Rasterize each icon size directly from the AEME SVG artwork.

Generation needs Node.js and sharp. STP_ICON_SHARP_MODULE may point to an
existing sharp installation. App builds use the generated resources.
"""
import struct
import subprocess
import xml.etree.ElementTree as ET
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SVG_NS = "http://www.w3.org/2000/svg"
ET.register_namespace("", SVG_NS)
RASTERIZER = """
const fs = require('node:fs');
const sharp = require(process.env.STP_ICON_SHARP_MODULE || 'sharp');
sharp(fs.readFileSync(0)).png().toBuffer().then(
    png => process.stdout.write(png),
    error => { process.stderr.write(String(error)); process.exitCode = 1; }
);
"""


def render_icon(size):
    suffix = "-small" if size in (16, 24) else ""
    source = ROOT / "images" / f"stpviewer-aeme{suffix}.svg"
    drawing = ET.fromstring(source.read_bytes())
    if drawing.tag != f"{{{SVG_NS}}}svg" or drawing.get("viewBox") != "0 0 512 512":
        raise ValueError(f"Expected a square AEME SVG: {source}")
    drawing.set("width", str(size))
    drawing.set("height", str(size))
    png = subprocess.run(
        ["node", "-e", RASTERIZER],
        input=ET.tostring(drawing, encoding="utf-8"),
        stdout=subprocess.PIPE,
        check=True,
    ).stdout
    if png[:8] != b"\x89PNG\r\n\x1a\n" or struct.unpack(">IIBB", png[16:26]) != (size, size, 8, 6):
        raise ValueError(f"Expected an {size}×{size} RGBA PNG: {source}")
    return png
