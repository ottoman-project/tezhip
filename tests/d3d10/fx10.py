#!/usr/bin/env python3
"""Wraps an fx_4_0 or fx_4_1 binary in a DXBC container as its FX10 chunk, with the container's checksum.

D3D10CreateEffectFromMemory takes effects as the compiler hands them to applications (D3DCompile and fxc write a DXBC
container holding the effect in an FX10 chunk); vkd3d-compiler writes the effect alone.

Usage: fx10.py <input.fx> <output.dxbc>"""
import struct, sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from aon9 import checksum

source, output = sys.argv[1], sys.argv[2]
effect = open(source, 'rb').read()
if struct.unpack_from('<I', effect, 0)[0] not in (0xfeff1001, 0xfeff1011):
    sys.exit(f'{source}: not an fx_4_0 or fx_4_1 binary')
chunk = b'FX10' + struct.pack('<I', len(effect)) + effect
head = struct.pack('<4s16sIII', b'DXBC', bytes(16), 1, 36 + len(chunk), 1) + struct.pack('<I', 36)
out = bytearray(head + chunk)
struct.pack_into('<4I', out, 4, *checksum(bytes(out)))
open(output, 'wb').write(bytes(out))
