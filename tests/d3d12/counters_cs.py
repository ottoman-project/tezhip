#!/usr/bin/env python3
"""Writes counters.cs.dxbc, the compute shader of tests/d3d12/counters.c: UAV counters, which
vkd3d's HLSL compiler does not take (IncrementCounter, DecrementCounter, append and consume
buffers). Its tokens are written here from the shader model 5 token format, after this listing:

    cs_5_0
    dcl_globalFlags refactoringAllowed
    dcl_uav_structured_opc u0, 4
    dcl_uav_structured_opc u1, 4
    dcl_input vThreadID.x
    dcl_temps 2
    dcl_thread_group 8, 1, 1
    imm_atomic_alloc r0.x, u0                       // the index u0's counter gives
    iadd r1.x, vThreadID.x, l(100)
    store_structured u0.x, r0.x, l(0), r1.x         // u0[index] = id + 100
    ult r0.y, vThreadID.x, l(3)
    if_nz r0.y
      imm_atomic_consume r0.x, u1                   // the first 3 threads take one of u1's
      store_structured u1.x, r0.x, l(0), vThreadID.x
    endif
    ret

`vkd3d-compiler -x dxbc-tpf -b d3d-asm tests/d3d12/counters.cs.dxbc` prints it back.
Usage: counters_cs.py OUTPUT"""
import struct
import sys

import dxbc


def instruction(opcode, operands, flags=0):
    """An instruction token (its length in bits 24-30) and its operands' tokens."""
    return [opcode | flags | ((1 + len(operands)) << 24)] + operands


# Operand tokens: components (bits 0-1), selection (2-3) with mask or component (4-7), type
# (12-19), index dimension (20-21).
def temp_mask(register, mask):
    return [0x2 | (mask << 4) | (1 << 20), register]


def temp_select(register, component):
    return [0x2 | (2 << 2) | (component << 4) | (1 << 20), register]


def uav(register):
    return [(30 << 12) | (1 << 20), register]


def uav_mask(register, mask):
    return [0x2 | (mask << 4) | (30 << 12) | (1 << 20), register]


THREAD_ID_X = [0x2 | (2 << 2) | (32 << 12)]


def immediate(value):
    return [0x1 | (4 << 12), value]


X, Y = 1, 2
body = (
    instruction(0x6A, [], flags=1 << 11)                                          # dcl_globalFlags refactoringAllowed
    + instruction(0x9E, uav(0) + [4], flags=1 << 23)                              # dcl_uav_structured_opc u0, 4
    + instruction(0x9E, uav(1) + [4], flags=1 << 23)                              # dcl_uav_structured_opc u1, 4
    + instruction(0x5F, [0x2 | (X << 4) | (32 << 12)])                            # dcl_input vThreadID.x
    + instruction(0x68, [2])                                                      # dcl_temps 2
    + instruction(0x9B, [8, 1, 1])                                                # dcl_thread_group 8, 1, 1
    + instruction(0xB2, temp_mask(0, X) + uav(0))                                 # imm_atomic_alloc r0.x, u0
    + instruction(0x1E, temp_mask(1, X) + THREAD_ID_X + immediate(100))           # iadd r1.x, vThreadID.x, l(100)
    + instruction(0xA8, uav_mask(0, X) + temp_select(0, 0) + immediate(0) + temp_select(1, 0))
    + instruction(0x4F, temp_mask(0, Y) + THREAD_ID_X + immediate(3))             # ult r0.y, vThreadID.x, l(3)
    + instruction(0x1F, temp_select(0, 1), flags=1 << 18)                         # if_nz r0.y
    + instruction(0xB3, temp_mask(0, X) + uav(1))                                 # imm_atomic_consume r0.x, u1
    + instruction(0xA8, uav_mask(1, X) + temp_select(0, 0) + immediate(0) + THREAD_ID_X)
    + instruction(0x15, [])                                                       # endif
    + instruction(0x3E, [])                                                       # ret
)
# Version (compute shader 5.0) and length.
program = [(5 << 16) | (5 << 4), 2 + len(body)] + body


signature = struct.pack("<2I", 0, 8)
shader = dxbc.container([(b"ISGN", signature), (b"OSGN", signature), (b"SHEX", struct.pack(f"<{len(program)}I", *program))])
with open(sys.argv[1], "wb") as out:
    out.write(shader)
