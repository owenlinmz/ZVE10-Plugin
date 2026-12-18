"""Encode the demonstration's RGB PPM frames as PNGs using the standard library."""

import argparse
import struct
from pathlib import Path
import zlib


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


def convert(source):
    with source.open("rb") as file:
        magic = file.readline().strip()
        width, height = map(int, file.readline().split())
        depth = file.readline().strip()
        pixels = file.read()
    stride = width * 3
    if magic != b"P6" or depth != b"255" or len(pixels) != stride * height:
        raise ValueError(f"Invalid RGB PPM frame in {source}")
    rows = b"".join(b"\0" + pixels[i:i + stride] for i in range(0, len(pixels), stride))
    header = struct.pack(">2I5B", width, height, 8, 2, 0, 0, 0)
    source.with_suffix(".png").write_bytes(
        b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
        + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b"")
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("frames", type=Path, nargs="+")
    for source in parser.parse_args().frames:
        convert(source)


if __name__ == "__main__":
    main()
