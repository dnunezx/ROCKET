#!/usr/bin/env python3
"""Convert an image to ROCKET's fixed 140x200 QUICKSTART.RCOV cache."""

import argparse
import struct
from pathlib import Path

try:
    from PIL import Image
except ImportError as exc:
    raise SystemExit("Pillow is required: python -m pip install Pillow") from exc


WIDTH = 140
HEIGHT = 200
MAGIC = 0x564F4352  # RCOV, little endian
HEADER_SIZE = 64


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("input", type=Path, help="source PNG/JPEG/TIFF image")
    parser.add_argument("output", type=Path, help="destination QUICKSTART.RCOV")
    args = parser.parse_args()

    with Image.open(args.input) as image:
        rgba = image.convert("RGBA").resize((WIDTH, HEIGHT), Image.Resampling.LANCZOS)
        payload = rgba.tobytes("raw", "RGBA")

    header = struct.pack(
        "<IHHHHBBHI11I",
        MAGIC,
        1,
        HEADER_SIZE,
        WIDTH,
        HEIGHT,
        0,  # PSMCT32
        4,
        0,
        len(payload),
        *([0] * 11),
    )
    if len(header) != HEADER_SIZE:
        raise RuntimeError("internal RCOV header size mismatch")

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(header + payload)
    print(f"Wrote {args.output} ({WIDTH}x{HEIGHT}, {len(header) + len(payload)} bytes)")


if __name__ == "__main__":
    main()
