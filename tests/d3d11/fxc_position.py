#!/usr/bin/env python3
"""fxc_position.py IN OUT TAG [pass-through]: copies DXBC container IN to OUT with SV_Position's
system value 0 in signature chunk TAG (ISGN or OSGN), checksum recomputed; with `pass-through`,
also without its hull program's control-point phase.

fxc writes SV_Position that way in a hull shader's output control points and a domain shader's
input ones, where vkd3d-compiler writes D3D_NAME_POSITION; and it leaves out the control-point
phase of a hull shader returning its input control points, which then pass through, where vkd3d
writes the copy. tests/d3d11/geometry.sh makes such fixtures from vkd3d's output for
tests/d3d11/geometry.c. The checksum is DXBC's MD5 variant (src/rumi/dxbc/dxbc_checksum.yugo)."""
import math
import struct
import sys

SHIFTS = [7, 12, 17, 22] * 4 + [5, 9, 14, 20] * 4 + [4, 11, 16, 23] * 4 + [6, 10, 15, 21] * 4
CONSTANTS = [int(abs(math.sin(i + 1)) * 2**32) & 0xFFFFFFFF for i in range(64)]


def md5_block(state, words):
    a, b, c, d = state
    for i in range(64):
        if i < 16:
            f, g = (b & c) | (~b & d), i
        elif i < 32:
            f, g = (d & b) | (~d & c), (5 * i + 1) % 16
        elif i < 48:
            f, g = b ^ c ^ d, (3 * i + 5) % 16
        else:
            f, g = c ^ (b | ~d), (7 * i) % 16
        f = (f + a + CONSTANTS[i] + words[g]) & 0xFFFFFFFF
        a, d, c = d, c, b
        b = (b + ((f << SHIFTS[i]) | (f >> (32 - SHIFTS[i])))) & 0xFFFFFFFF
    return [(x + y) & 0xFFFFFFFF for x, y in zip(state, (a, b, c, d))]


def checksum(data):
    state = [0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476]
    body = data[20:]
    full = len(body) // 64
    for block in range(full):
        state = md5_block(state, list(struct.unpack_from('<16I', body, 64 * block)))
    tail = body[64 * full:]
    bits = (len(body) * 8) & 0xFFFFFFFF
    if len(tail) >= 56:
        last = bytearray(64)
        last[:len(tail)] = tail
        last[len(tail)] = 0x80
        state = md5_block(state, list(struct.unpack('<16I', last)))
        words = [0] * 16
    else:
        last = bytearray(64)
        last[4:4 + len(tail)] = tail
        last[4 + len(tail)] = 0x80
        words = list(struct.unpack('<16I', last))
    words[0] = bits
    words[15] = (bits >> 2) | 1
    return md5_block(state, words)


def without_control_points(program):
    """SHEX chunk data less its hs_control_point_phase (opcode 114) and everything up to the next
    phase (115 fork, 116 join), its length token made to match."""
    tokens = list(struct.unpack(f'<{len(program) // 4}I', program))
    at, cut = 2, None
    while at < len(tokens):
        opcode = tokens[at] & 0x7FF
        length = tokens[at + 1] if opcode == 35 else (tokens[at] >> 24) & 0x7F
        if opcode == 114:
            cut = at
        elif opcode in (115, 116) and cut is not None:
            del tokens[cut:at]
            tokens[1] = len(tokens)
            return struct.pack(f'<{len(tokens)}I', *tokens)
        at += max(length, 1)
    sys.exit('no control-point phase before a fork or join phase')


def rebuilt(data, chunks):
    """A container of `chunks` (tag, data) in turn, with `data`'s header."""
    table = 32 + 4 * len(chunks)
    body, offsets = b'', []
    for tag, chunk in chunks:
        offsets.append(table + len(body))
        body += tag + struct.pack('<I', len(chunk)) + chunk
    out = bytearray(data[:32]) + struct.pack(f'<{len(chunks)}I', *offsets) + body
    struct.pack_into('<II', out, 24, len(out), len(chunks))
    return out


def main():
    source, target, tag = sys.argv[1], sys.argv[2], sys.argv[3].encode()
    pass_through = len(sys.argv) > 4 and sys.argv[4] == 'pass-through'
    data = bytearray(open(source, 'rb').read())
    if bytes(data[20:]) and struct.unpack_from('<4I', data, 4) != tuple(checksum(data)):
        sys.exit(f'{source}: checksum does not match')
    changed = 0
    for i in range(struct.unpack_from('<I', data, 28)[0]):
        offset = struct.unpack_from('<I', data, 32 + 4 * i)[0]
        if data[offset:offset + 4] != tag:
            continue
        start = offset + 8
        count, header = struct.unpack_from('<II', data, start)
        for e in range(count):
            at = start + header + 24 * e
            name = struct.unpack_from('<I', data, at)[0]
            text = data[start + name:data.index(b'\0', start + name)].decode().upper()
            if text == 'SV_POSITION' and struct.unpack_from('<I', data, at + 8)[0] == 1:
                struct.pack_into('<I', data, at + 8, 0)
                changed += 1
    if changed != 1:
        sys.exit(f'{source}: {changed} SV_Position elements of system value 1 in {tag.decode()}')
    if pass_through:
        chunks = []
        for i in range(struct.unpack_from('<I', data, 28)[0]):
            offset = struct.unpack_from('<I', data, 32 + 4 * i)[0]
            size = struct.unpack_from('<I', data, offset + 4)[0]
            chunk_tag, chunk = bytes(data[offset:offset + 4]), bytes(data[offset + 8:offset + 8 + size])
            chunks.append((chunk_tag, without_control_points(chunk) if chunk_tag in (b'SHEX', b'SHDR') else chunk))
        data = rebuilt(data, chunks)
    struct.pack_into('<4I', data, 4, *checksum(data))
    open(target, 'wb').write(data)


if __name__ == '__main__':
    main()
