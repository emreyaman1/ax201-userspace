"""Writes a small test picture (a colour gradient, no photograph) to send over
AirDrop. Usage: make_png.py <output.png>"""
import struct
import sys
import zlib


def chunk(kind, data):
    body = kind + data
    return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body))


def main(path):
    width = height = 256
    rows = bytearray()
    for y in range(height):
        rows.append(0)  # no filter
        for x in range(width):
            rows += bytes((x, y, 255 - (x + y) // 2))
    png = (b"\x89PNG\r\n\x1a\n"
           + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(bytes(rows), 9))
           + chunk(b"IEND", b""))
    with open(path, "wb") as out:
        out.write(png)
    print("yazildi: %s (%d bayt)" % (path, len(png)))


if __name__ == "__main__":
    main(sys.argv[1])
