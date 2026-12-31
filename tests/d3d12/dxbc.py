"""DXBC containers for the D3D12 tests' generated shaders: chunks in a container, and DXBC's
checksum (MD5 of the bytes from 20 on, with its own last block, as Rumi's dxbc_checksum computes
it)."""
import math
import struct

_SHIFTS = [7, 12, 17, 22] * 4 + [5, 9, 14, 20] * 4 + [4, 11, 16, 23] * 4 + [6, 10, 15, 21] * 4
_CONSTANTS = [int(abs(math.sin(i + 1)) * 2**32) & 0xFFFFFFFF for i in range(64)]


def _md5_block(state, words):
    """MD5's block transform (RFC 1321)."""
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
        f = (f + a + _CONSTANTS[i] + words[g]) & 0xFFFFFFFF
        a, d, c = d, c, b
        b = (b + ((f << _SHIFTS[i]) | (f >> (32 - _SHIFTS[i])))) & 0xFFFFFFFF
    return [(x + y) & 0xFFFFFFFF for x, y in zip(state, [a, b, c, d])]


def checksum(container):
    data = container[20:]
    state = [0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476]
    full = len(data) // 64
    for k in range(full):
        state = _md5_block(state, list(struct.unpack_from("<16I", data, 64 * k)))
    tail = data[64 * full:]
    bits = (len(data) * 8) & 0xFFFFFFFF
    block = bytearray(64)
    if len(tail) >= 56:
        block[: len(tail)] = tail
        block[len(tail)] = 0x80
        state = _md5_block(state, list(struct.unpack("<16I", block)))
        words = [0] * 16
    else:
        block[4 : 4 + len(tail)] = tail
        block[4 + len(tail)] = 0x80
        words = list(struct.unpack("<16I", block))
    words[0], words[15] = bits, (bits >> 2) | 1
    state = _md5_block(state, words)
    return struct.pack("<4I", *state)


def container(chunks):
    """A container of (tag, bytes) chunks, its checksum filled in."""
    header = 32 + 4 * len(chunks)
    offsets, body, at = [], b"", header
    for tag, data in chunks:
        offsets.append(at)
        part = tag + struct.pack("<I", len(data)) + data
        body += part
        at += len(part)
    whole = b"DXBC" + bytes(16) + struct.pack("<3I", 1, at, len(chunks)) + struct.pack(f"<{len(chunks)}I", *offsets) + body
    return whole[:4] + checksum(whole) + whole[20:]


def chunks(data):
    """A container's (tag, bytes) chunks."""
    count = struct.unpack_from("<I", data, 28)[0]
    found = []
    for k in range(count):
        at = struct.unpack_from("<I", data, 32 + 4 * k)[0]
        size = struct.unpack_from("<I", data, at + 4)[0]
        found.append((data[at : at + 4], data[at + 8 : at + 8 + size]))
    return found
