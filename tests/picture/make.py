#!/usr/bin/env python3
"""Writes tests/picture's PNG files, and prints the CRC-32 of each one's B, G, R, alpha rows with color multiplied by alpha (main.yugo).

  python3 tests/picture/make.py

Every row takes the next of the five filters. The files differ in their channels, their depth and the kind of deflate block."""
import struct
import zlib
from pathlib import Path

HERE = Path(__file__).parent
W, H = 23, 17
CHANNELS = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}


def value(x, y, c):
    return (x * 11 + y * 7 + c * 50 + (x * y * (c + 3)) % 29) % 256


def paeth(a, b, c):
    p = a + b - c
    return min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]


def filtered(rows, texel):
    out, last = bytearray(), bytes(len(rows[0]))
    for y, row in enumerate(rows):
        out.append(y % 5)
        for k, byte in enumerate(row):
            a, b, c = (row[k - texel] if k >= texel else 0), last[k], (last[k - texel] if k >= texel else 0)
            out.append((byte - [0, a, b, (a + b) // 2, paeth(a, b, c)][y % 5]) % 256)
        last = row
    return bytes(out)


def chunk(name, data):
    return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))


def write(name, kind, depth, level, strategy):
    channels, palette = CHANNELS[kind], [(k * 5 % 256, 255 - k, k * k % 256, 255 if k > 99 else k * 2) for k in range(256)]
    rows = [b"".join(bytes([value(x, y, c)]) * (depth // 8) for x in range(W) for c in range(channels)) for y in range(H)]
    packer = zlib.compressobj(level, zlib.DEFLATED, 15, 9, strategy)
    data = packer.compress(filtered(rows, channels * depth // 8)) + packer.flush()
    file = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, depth, kind, 0, 0, 0))
    if kind == 3:
        file += chunk(b"PLTE", bytes(v for p in palette for v in p[:3])) + chunk(b"tRNS", bytes(p[3] for p in palette[:100]))
    half = len(data) // 2
    (HERE / f"{name}.png").write_bytes(file + chunk(b"IDAT", data[:half]) + chunk(b"IDAT", data[half:]) + chunk(b"IEND", b""))
    texels = bytearray()
    for y in range(H):
        for x in range(W):
            v = [value(x, y, c) for c in range(channels)]
            r, g, b, a = {0: lambda: (v[0], v[0], v[0], 255), 2: lambda: (*v, 255), 3: lambda: palette[v[0]],
                          4: lambda: (v[0], v[0], v[0], v[1]), 6: lambda: v}[kind]()
            texels += bytes([*((c * a + 127) // 255 for c in (b, g, r)), a])
    print(f"{name}: {zlib.crc32(texels):#x}")


write("gray", 0, 8, 0, zlib.Z_DEFAULT_STRATEGY)          # stored
write("color", 2, 8, 9, zlib.Z_FIXED)                    # fixed codes
write("palette", 3, 8, 9, zlib.Z_DEFAULT_STRATEGY)       # codes of its own
write("gray_alpha16", 4, 16, 9, zlib.Z_DEFAULT_STRATEGY)
write("color_alpha", 6, 8, 9, zlib.Z_DEFAULT_STRATEGY)
