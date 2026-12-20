#!/usr/bin/env python3
"""Convert a binary PPM (P6) - what the QEMU monitor's screendump writes - to PNG."""
import struct
import sys
import zlib


def chunk(tag: bytes, data: bytes) -> bytes:
    body = tag + data
    return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)


def main(src: str, dst: str) -> None:
    with open(src, "rb") as f:
        magic = f.readline().strip()
        if magic != b"P6":
            sys.exit(f"not a P6 ppm: {magic!r}")
        line = f.readline()
        while line.startswith(b"#"):
            line = f.readline()
        w, h = (int(x) for x in line.split())
        f.readline()  # maxval
        data = f.read(w * h * 3)
    if len(data) < w * h * 3:
        sys.exit("short ppm data")
    raw = b"".join(b"\x00" + data[y * w * 3:(y + 1) * w * 3] for y in range(h))
    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 6))
    png += chunk(b"IEND", b"")
    with open(dst, "wb") as f:
        f.write(png)
    print(f"{dst} {w}x{h}")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
