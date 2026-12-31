#!/usr/bin/env python3
"""Gives tests/d3d10/effects.fx's solid pass a value expression for its blend factor, as fxc writes expressions (vkd3d
writes none): an FXLVM container (FXLC code, CLI4 literals, CTAB naming `tint`) appended to the effect's unstructured
section, and the pass's AB_BlendFactor assignment made a value expression (kind 6) pointing at it. The structured part
refers into the unstructured section by offset and follows it, so appending keeps every offset.

The expression, with tint = (x, y, z, w):
    float4(ceil(3 * x), floor(-y), log2(|z|) (0 for 0), w ? 0.75 : 0.25)
tests/d3d10/effects.c checks what Apply sets from it.

Usage: fx_expression.py <input.fx> <output.fx>   (fx_4_0 binaries, before fx10.py wraps them)"""
import struct, sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from aon9 import checksum

LITERAL, CONSTANT, OUTPUT, TEMPORARY = 1, 2, 4, 7


def container(chunks):
    """A DXBC container of (tag, data) chunks, its checksum computed."""
    head = 32 + 4 * len(chunks)
    offsets, body = [], b''
    for tag, data in chunks:
        offsets.append(head + len(body))
        body += tag + struct.pack('<I', len(data)) + data
    out = bytearray(struct.pack('<4s16sIII', b'DXBC', bytes(16), 1, head + len(body), len(chunks)) +
                    b''.join(struct.pack('<I', o) for o in offsets) + body)
    struct.pack_into('<4I', out, 4, *checksum(bytes(out)))
    return bytes(out)


def instruction(opcode, components, destination, *sources, scalar=False):
    words = [(opcode << 20) | components | (0x80000000 if scalar else 0), len(sources)]
    for file, address in list(sources) + [destination]:
        words += [0, file, address]
    return words


def expression():
    code = []
    code += instruction(0x205, 1, (TEMPORARY, 0), (LITERAL, 0), (CONSTANT, 0), scalar=True)   # r0 = 3 * x
    code += instruction(0x13a, 1, (OUTPUT, 0), (TEMPORARY, 0))                               # ceil
    code += instruction(0x101, 1, (TEMPORARY, 1), (CONSTANT, 1))                             # r1 = -y
    code += instruction(0x139, 1, (OUTPUT, 1), (TEMPORARY, 1))                               # floor
    code += instruction(0x106, 1, (OUTPUT, 2), (CONSTANT, 2))                                # log
    code += instruction(0x137, 1, (TEMPORARY, 2), (CONSTANT, 3))                             # r2 = w != 0
    code += instruction(0x301, 1, (OUTPUT, 3), (TEMPORARY, 2), (LITERAL, 1), (LITERAL, 2))   # movc
    fxlc = struct.pack('<I', 7) + struct.pack('<%dI' % len(code), *code)
    cli4 = struct.pack('<I4f', 4, 3.0, 0.75, 0.25, 0.0)
    # CTAB: header (size, creator, version, count, entries, flags, target), one entry for tint at c0, then names.
    entries = 28
    names = entries + 20
    ctab = struct.pack('<7I', 28, 0, 0x46580400, 1, entries, 0x100, 0)
    ctab += struct.pack('<IHHHHII', names, 2, 0, 1, 0, 0, 0) + b'tint\0'
    ctab += bytes(-len(ctab) % 4)
    return container([(b'CLI4', cli4), (b'FXLC', fxlc), (b'CTAB', ctab)])


def main():
    source, output = sys.argv[1], sys.argv[2]
    fx = bytearray(open(source, 'rb').read())
    word = lambda at: struct.unpack_from('<I', fx, at)[0]
    if word(0) != 0xfeff1001:
        sys.exit(f'{source}: not an fx_4_0 binary')
    header = [word(4 * k) for k in range(19)]
    unstructured, size = 76, header[8]
    data = lambda offset: word(unstructured + offset)
    name = lambda offset: fx[unstructured + offset:fx.index(b'\0', unstructured + offset)].decode()

    at = unstructured + size
    def annotations():
        nonlocal at
        count = word(at); at += 4
        for _ in range(count):
            t = word(at + 4); at += 8
            at += 4 if data(t + 4) == 1 else 4 * (data(t + 8) or 1)
    for _ in range(header[1]):
        variables = word(at + 12); at += 20; annotations()
        for _ in range(variables):
            at += 24; annotations()
    for _ in range(header[3]):
        t = word(at + 4); at += 16
        kind, elements = data(t + 24), data(t + 8)
        for _ in range(elements or 1):
            if kind == 1 or kind in (5, 6, 7): at += 4
            elif kind == 8: at += 8
            elif kind in (2, 3, 4, 21): at += 4 + 16 * word(at)
        annotations()
    target = None
    for _ in range(header[7]):
        technique = name(word(at)); passes = word(at + 4); at += 8; annotations()
        for _ in range(passes):
            pass_name = name(word(at)); assignments = word(at + 4); at += 8; annotations()
            for _ in range(assignments):
                if technique == 'solid' and pass_name == 'p0' and word(at) == 10: target = at
                at += 16
    if target is None:
        sys.exit(f'{source}: no blend factor assignment in technique solid, pass p0')

    blob = expression()
    offset = size + (-size % 4)
    added = bytes(offset - size) + struct.pack('<I', len(blob)) + blob
    struct.pack_into('<II', fx, target + 8, 6, offset)        # kind: value expression; its offset
    fx[unstructured + size:unstructured + size] = added
    struct.pack_into('<I', fx, 32, size + len(added))         # the unstructured section's size
    open(output, 'wb').write(bytes(fx))


if __name__ == '__main__':
    main()
