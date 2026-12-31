#!/usr/bin/env python3
"""Writes embedded.cs.dxbc: embedded.cs.hlsl compiled by vkd3d-compiler (which has no
RootSignature attribute), with an RTS0 part added as that attribute adds one: version 1.0, one
descriptor table of UAV u0, visible to every stage.
Usage: embedded_cs.py COMPILED OUTPUT
  vkd3d-compiler -x hlsl -p cs_5_0 -b dxbc-tpf -o COMPILED tests/d3d12/embedded.cs.hlsl"""
import struct
import sys

import dxbc

table = 24 + 12
part = (struct.pack("<6I", 1, 1, 24, 0, table + 8 + 20, 0)       # version, 1 parameter at 24, no samplers
        + struct.pack("<3I", 0, 0, table)                        # a table, visible to all, its ranges' header at 36
        + struct.pack("<2I", 1, table + 8)                       # one range, at 44
        + struct.pack("<5I", 1, 1, 0, 0, 0xFFFFFFFF))            # UAV, 1 descriptor, u0, space 0, appended
compiled = open(sys.argv[1], "rb").read()
with open(sys.argv[2], "wb") as out:
    out.write(dxbc.container(dxbc.chunks(compiled) + [(b"RTS0", part)]))
