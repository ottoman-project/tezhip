#!/usr/bin/env python3
"""Appends an Aon9 chunk to a Shader Model 4.0 DXBC container, with the container's checksum recomputed.

fxc's *_4_0_level_9_x profiles write a program's Direct3D 9 form in an Aon9 chunk beside its Shader Model 4 code, and
a 9_x device takes only programs that carry one. vkd3d-compiler writes those profiles' code without
it. Tezhip checks that the chunk is there and does not read it, so the fixtures' chunk is four zero bytes: these are
fixtures of the rule, not Direct3D 9 programs.

Usage: aon9.py <input.dxbc> <output.dxbc>"""
import struct, sys

SHIFTS = [7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21]
CONSTANTS = [int(abs(__import__('math').sin(i + 1)) * 2**32) & 0xffffffff for i in range(64)]


def md5_block(state, words):
    a, b, c, d = state
    for i in range(64):
        if i < 16: f, g = (b & c) | (~b & d), i
        elif i < 32: f, g = (d & b) | (~d & c), (5 * i + 1) % 16
        elif i < 48: f, g = b ^ c ^ d, (3 * i + 5) % 16
        else: f, g = c ^ (b | ~d), (7 * i) % 16
        x = (a + (f & 0xffffffff) + CONSTANTS[i] + words[g]) & 0xffffffff
        s = SHIFTS[(i // 16) * 4 + i % 4]
        a, d, c, b = d, c, b, (b + ((x << s) | (x >> (32 - s)))) & 0xffffffff
    return [(v + w) & 0xffffffff for v, w in zip(state, (a, b, c, d))]


def checksum(container):
    """DXBC's checksum (rumi's dxbc_checksum.yugo): MD5's compression from offset 20, with DXBC's final padding."""
    data = container[20:]
    state = [0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476]
    full = len(data) // 64
    for k in range(full):
        state = md5_block(state, list(struct.unpack('<16I', data[64 * k:64 * k + 64])))
    tail = data[64 * full:]
    bits = (len(data) * 8) & 0xffffffff
    if len(tail) >= 56:
        block = bytearray(64); block[:len(tail)] = tail; block[len(tail)] = 0x80
        state = md5_block(state, list(struct.unpack('<16I', bytes(block))))
        words = [0] * 16
    else:
        block = bytearray(64); block[4:4 + len(tail)] = tail; block[4 + len(tail)] = 0x80
        words = list(struct.unpack('<16I', bytes(block)))
    words[0], words[15] = bits, (bits >> 2) | 1
    return md5_block(state, words)


def main():
    source, output = sys.argv[1], sys.argv[2]
    blob = open(source, 'rb').read()
    if blob[:4] != b'DXBC':
        sys.exit(f'{source}: not a DXBC container')
    total, count = struct.unpack_from('<II', blob, 24)
    if list(checksum(blob)) != list(struct.unpack_from('<4I', blob, 4)):
        sys.exit(f'{source}: its checksum is not its own (the port of the checksum is wrong)')
    offsets = [struct.unpack_from('<I', blob, 32 + 4 * k)[0] + 4 for k in range(count)]
    body = blob[32 + 4 * count:total]
    chunk = b'Aon9' + struct.pack('<I', 4) + bytes(4)
    head = struct.pack('<4s16sIII', b'DXBC', bytes(16), 1, 32 + 4 * (count + 1) + len(body) + len(chunk), count + 1)
    table = b''.join(struct.pack('<I', o) for o in offsets) + struct.pack('<I', 32 + 4 * (count + 1) + len(body))
    out = bytearray(head + table + body + chunk)
    struct.pack_into('<4I', out, 4, *checksum(bytes(out)))
    open(output, 'wb').write(bytes(out))


if __name__ == '__main__':
    main()
