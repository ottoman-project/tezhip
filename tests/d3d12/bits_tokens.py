"""Writes bits.cs.dxbc for tests/d3d12/bits.c, in shader model 5's token format: HLSL cannot ask for these instructions with every
width and offset, and its compilers write them themselves. For each thread, four lanes a register:

    cs_5_0
    dcl_resource_raw t0
    dcl_uav_raw u0
    dcl_input vThreadID.x
    dcl_temps 5
    dcl_thread_group 64, 1, 1
    imul null, r0.x, vThreadID.x, l(48)
    ld_raw r1, r0.x, t0             values
    iadd r0.y, r0.x, l(16)
    ld_raw r2, r0.y, t0             widths
    iadd r0.y, r0.x, l(32)
    ld_raw r3, r0.y, t0             offsets
    imul null, r0.x, vThreadID.x, l(112)
    ubfe, ibfe, bfi (into r1.yzwx), countbits, firstbit_hi, firstbit_lo and firstbit_shi, each into r4
    and stored at r0.x + 16k
    ret
"""
import pathlib
import struct
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE))
import dxbc  # noqa: E402

TEMP, RESOURCE, UAV, THREAD = 0, 7, 30, 32
XYZW, YZWX = 0b11100100, 0b00111001


def instruction(opcode, *operands):
    words = [w for operand in operands for w in operand]
    return [opcode | ((1 + len(words)) << 24)] + words


def masked(kind, register, mask=15): return [0x2 | (mask << 4) | (kind << 12) | (1 << 20), register]
def swizzled(kind, register, swizzle=XYZW): return [0x2 | (1 << 2) | (swizzle << 4) | (kind << 12) | (1 << 20), register]
def select(register, component): return [0x2 | (2 << 2) | (component << 4) | (1 << 20), register]
def literal(value): return [0x4001, value]


thread, null = [0x2 | (2 << 2) | (THREAD << 12)], [0xD000]
values, widths, offsets = (swizzled(TEMP, k) for k in (1, 2, 3))
body = (instruction(0xA1, [(RESOURCE << 12) | (1 << 20), 0]) + instruction(0x9D, [(UAV << 12) | (1 << 20), 0])
        + instruction(0x5F, [0x2 | (1 << 4) | (THREAD << 12)]) + instruction(0x68, [5]) + instruction(0x9B, [64, 1, 1])
        + instruction(0x26, null, masked(TEMP, 0, 1), thread, literal(48))
        + instruction(0xA5, masked(TEMP, 1), select(0, 0), swizzled(RESOURCE, 0)))
for k, at in ((2, 16), (3, 32)):
    body += (instruction(0x1E, masked(TEMP, 0, 2), select(0, 0), literal(at))
             + instruction(0xA5, masked(TEMP, k), select(0, 1), swizzled(RESOURCE, 0)))
body += instruction(0x26, null, masked(TEMP, 0, 1), thread, literal(112))
operations = [(138, (widths, offsets, values)), (139, (widths, offsets, values)), (140, (widths, offsets, values, swizzled(TEMP, 1, YZWX))),
              (134, (values,)), (135, (values,)), (136, (values,)), (137, (values,))]
for k, (opcode, sources) in enumerate(operations):
    body += (instruction(opcode, masked(TEMP, 4), *sources) + instruction(0x1E, masked(TEMP, 0, 2), select(0, 0), literal(16 * k))
             + instruction(0xA6, masked(UAV, 0), select(0, 1), swizzled(TEMP, 4)))
body += instruction(0x3E)
program = [(5 << 16) | (5 << 4), 2 + len(body)] + body
empty = struct.pack("<2I", 0, 8)
(HERE / "bits.cs.dxbc").write_bytes(dxbc.container([(b"ISGN", empty), (b"OSGN", empty), (b"SHEX", struct.pack(f"<{len(program)}I", *program))]))
