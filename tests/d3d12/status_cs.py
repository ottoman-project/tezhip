#!/usr/bin/env python3
"""Writes tests/d3d12/tiled.c's residency programs: status.cs.dxil (status.cs.hlsl by the pinned
DXC) and status.cs.dxbc, whose tokens are written here from the shader model 5 token format (fxc's
ld_s and check_access_fully_mapped, which vkd3d's HLSL compiler does not take), after this listing:

    cs_5_0
    dcl_globalFlags refactoringAllowed
    dcl_resource_texture2d (float,float,float,float) t0
    dcl_uav_structured u0, 4
    dcl_input vThreadID.x
    dcl_temps 3
    dcl_thread_group 4, 1, 1
    and r0.x, vThreadID.x, l(1)
    ishl r0.x, r0.x, l(7)
    iadd r0.x, r0.x, l(5)                           // x: (k & 1) * 128 + 5
    ushr r0.y, vThreadID.x, l(1)
    ishl r0.y, r0.y, l(7)
    iadd r0.y, r0.y, l(5)                           // y: (k >> 1) * 128 + 5
    mov r0.zw, l(0, 0, 0, 0)                        // level 0
    ld_s r1.xyzw, r2.x, r0.xyzw, t0.xyzw
    check_access_fully_mapped r2.y, r2.x
    and r2.y, r2.y, l(1)
    store_structured u0.x, vThreadID.x, l(0), r2.y  // o[k]: mapped
    iadd r0.x, vThreadID.x, l(4)
    store_structured u0.x, r0.x, l(0), r2.x         // o[4 + k]: the status
    ret

`vkd3d-compiler -x dxbc-tpf -b d3d-asm tests/d3d12/status.cs.dxbc` prints it back.
Usage: status_cs.py"""
import pathlib
import struct
import subprocess

import dxbc

HERE = pathlib.Path(__file__).resolve().parent
DXC = HERE.parent.parent / "build/deps/dxc/bin/dxc"
subprocess.run([str(DXC), "-T", "cs_6_0", "-E", "main", "-Fo", str(HERE / "status.cs.dxil"), str(HERE / "status.cs.hlsl")],
               check=True, stdout=subprocess.DEVNULL)


def instruction(opcode, operands, flags=0):
    """An instruction token (its length in bits 24-30) and its operands' tokens."""
    return [opcode | flags | ((1 + len(operands)) << 24)] + operands


# Operand tokens: components (bits 0-1), selection (2-3) with mask, swizzle or component (4-11),
# type (12-19), index dimension (20-21).
def temp_mask(register, mask):
    return [0x2 | (mask << 4) | (1 << 20), register]


def temp_select(register, component):
    return [0x2 | (2 << 2) | (component << 4) | (1 << 20), register]


def temp_swizzle(register):
    return [0x2 | (1 << 2) | (0xE4 << 4) | (1 << 20), register]


def uav_mask(register, mask):
    return [0x2 | (mask << 4) | (30 << 12) | (1 << 20), register]


THREAD_ID_X = [0x2 | (2 << 2) | (32 << 12)]
RESOURCE_SWIZZLE = [0x2 | (1 << 2) | (0xE4 << 4) | (7 << 12) | (1 << 20), 0]


def immediate(value):
    return [0x1 | (4 << 12), value]


X, Y, Z, W = 1, 2, 4, 8
body = (
    instruction(0x6A, [], flags=1 << 11)                                          # dcl_globalFlags refactoringAllowed
    + instruction(0x58, [(7 << 12) | (1 << 20), 0, 0x5555], flags=3 << 11)        # dcl_resource_texture2d (float x4) t0
    + instruction(0x9E, [(30 << 12) | (1 << 20), 0, 4])                           # dcl_uav_structured u0, 4
    + instruction(0x5F, [0x2 | (X << 4) | (32 << 12)])                            # dcl_input vThreadID.x
    + instruction(0x68, [3])                                                      # dcl_temps 3
    + instruction(0x9B, [4, 1, 1])                                                # dcl_thread_group 4, 1, 1
    + instruction(0x01, temp_mask(0, X) + THREAD_ID_X + immediate(1))             # and r0.x, vThreadID.x, l(1)
    + instruction(0x29, temp_mask(0, X) + temp_select(0, 0) + immediate(7))       # ishl r0.x, r0.x, l(7)
    + instruction(0x1E, temp_mask(0, X) + temp_select(0, 0) + immediate(5))       # iadd r0.x, r0.x, l(5)
    + instruction(0x55, temp_mask(0, Y) + THREAD_ID_X + immediate(1))             # ushr r0.y, vThreadID.x, l(1)
    + instruction(0x29, temp_mask(0, Y) + temp_select(0, 1) + immediate(7))       # ishl r0.y, r0.y, l(7)
    + instruction(0x1E, temp_mask(0, Y) + temp_select(0, 1) + immediate(5))       # iadd r0.y, r0.y, l(5)
    + instruction(0x36, temp_mask(0, Z | W) + [0x2 | (4 << 12), 0, 0, 0, 0])      # mov r0.zw, l(0, 0, 0, 0)
    + instruction(0xDF, temp_mask(1, X | Y | Z | W) + temp_mask(2, X) + temp_swizzle(0) + RESOURCE_SWIZZLE)   # ld_s
    + instruction(0xEA, temp_mask(2, Y) + temp_select(2, 0))                      # check_access_fully_mapped r2.y, r2.x
    + instruction(0x01, temp_mask(2, Y) + temp_select(2, 1) + immediate(1))       # and r2.y, r2.y, l(1)
    + instruction(0xA8, uav_mask(0, X) + THREAD_ID_X + immediate(0) + temp_select(2, 1))
    + instruction(0x1E, temp_mask(0, X) + THREAD_ID_X + immediate(4))             # iadd r0.x, vThreadID.x, l(4)
    + instruction(0xA8, uav_mask(0, X) + temp_select(0, 0) + immediate(0) + temp_select(2, 0))
    + instruction(0x3E, [])                                                       # ret
)
program = [(5 << 16) | (5 << 4), 2 + len(body)] + body
signature = struct.pack("<2I", 0, 8)
shader = dxbc.container([(b"ISGN", signature), (b"OSGN", signature), (b"SHEX", struct.pack(f"<{len(program)}I", *program))])
(HERE / "status.cs.dxbc").write_bytes(shader)
