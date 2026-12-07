#!/usr/bin/env python3
"""Convert the binary PPM (P6) written by QEMU's M7332 framebuffer capture
to PNG, using only the standard library."""
import argparse
import struct
import zlib


def chunk(tag, data):
    return (struct.pack(">I", len(data)) + tag + data +
            struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("input")
    p.add_argument("output")
    args = p.parse_args()

    data = open(args.input, "rb").read()
    if data[:2] != b"P6":
        raise SystemExit("not a binary PPM")
    # QEMU writes exactly: P6\n<w> <h>\n<maxval>\n<pixels>
    lines = data.split(b"\n", 3)
    w, h = (int(x) for x in lines[1].split())
    maxval = int(lines[2])
    pixels = lines[3]
    if len(pixels) < w * h * 3:
        raise SystemExit("truncated PPM")

    raw = b"".join(b"\0" + pixels[y * w * 3:(y + 1) * w * 3]
                   for y in range(h))
    png = (b"\x89PNG\r\n\x1a\n" +
           chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
           chunk(b"IDAT", zlib.compress(raw, 9)) +
           chunk(b"IEND", b""))
    open(args.output, "wb").write(png)
    print(f"{w}x{h} -> {args.output}")


if __name__ == "__main__":
    main()
