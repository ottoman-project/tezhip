"""Writes tests/d3d11/forced.c's two stages reading SV_Coverage (which vkd3d's HLSL compiler refuses), from shader
model 5's token format. forced.ps_count.dxbc counts the covered samples into a target (its output signature
forced.ps_attr.dxbc's, one SV_Target):

    ps_5_0
    dcl_input vCoverage
    dcl_output o0.xyzw
    dcl_temps 1
    countbits r0.x, vCoverage.x
    utof o0.x, r0.x
    mov o0.yzw, l(0, 1.0, 0, 1.0)
    ret

forced.ps_uav.dxbc stores the count into a UAV at the pixel, for UAV-only rendering (an input signature of SV_Position
alone, no outputs):

    ps_5_0
    dcl_uav_typed_texture2d (uint,uint,uint,uint) u0
    dcl_input_ps_siv linear noperspective v0.xy, position
    dcl_input vCoverage
    dcl_temps 2
    ftou r0.xy, v0.xyxx
    countbits r1.x, vCoverage.x
    store_uav_typed u0.xyzw, r0.xyyy, r1.xxxx
    ret
"""
import pathlib
import struct
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE.parent / "d3d12"))
import dxbc  # noqa: E402


def instruction(opcode, operands):
    return [opcode | ((1 + len(operands)) << 24)] + operands


X, Y, Z, W = 1, 2, 4, 8
COVERAGE = [0x1 | (35 << 12)]                       # vCoverage: one component, D3D11_SB_OPERAND_TYPE_INPUT_COVERAGE_MASK


def swizzled(kind, register, swizzle):
    """A register of operand type `kind` (0 temp, 1 input, 30 UAV) read through `swizzle` (four 2-bit components)."""
    return [0x2 | (1 << 2) | (swizzle << 4) | (kind << 12) | (1 << 20), register]


def masked(kind, register, mask):
    return [0x2 | (mask << 4) | (kind << 12) | (1 << 20), register]


def select(kind, register, component):
    return [0x2 | (2 << 2) | (component << 4) | (kind << 12) | (1 << 20), register]


def signature(elements):
    """An input or output signature chunk of (name, system value, register, mask, used mask) elements, all floats."""
    header = struct.pack("<2I", len(elements), 8)
    names = b""
    offset = 8 + 24 * len(elements)
    body = b""
    for name, system, register, mask, used in elements:
        body += struct.pack("<6I", offset + len(names), 0, system, 3, register, mask | (used << 8))
        names += name.encode() + b"\0"
    while len(names) % 4: names += b"\xab"
    return header + body + names


def write(name, inputs, outputs, body):
    program = [(0 << 16) | (5 << 4), 2 + len(body)] + body
    shader = dxbc.container([(b"ISGN", inputs), (b"OSGN", outputs),
                             (b"SHEX", struct.pack(f"<{len(program)}I", *program))])
    (HERE / f"forced.{name}.dxbc").write_bytes(shader)


target = dict(dxbc.chunks((HERE / "forced.ps_attr.dxbc").read_bytes()))[b"OSGN"]
write("ps_count", signature([]), target, (
    instruction(0x5F, COVERAGE)                                                         # dcl_input vCoverage
    + instruction(0x65, masked(2, 0, X | Y | Z | W))                                    # dcl_output o0.xyzw
    + instruction(0x68, [1])                                                            # dcl_temps 1
    + instruction(0x86, masked(0, 0, X) + COVERAGE)                                     # countbits r0.x, vCoverage.x
    + instruction(0x56, masked(2, 0, X) + select(0, 0, 0))                              # utof o0.x, r0.x
    + instruction(0x36, masked(2, 0, Y | Z | W) + [0x2 | (4 << 12), 0, 0x3F800000, 0, 0x3F800000])   # mov o0.yzw, l(0, 1, 0, 1)
    + instruction(0x3E, [])                                                             # ret
))
write("ps_uav", signature([("SV_Position", 1, 0, 0xF, 0x3)]), signature([]), (
    # dcl_uav_typed_texture2d u0: dimension 3 (bits 11-15), uint returns
    [0x9C | (3 << 11) | (4 << 24), (30 << 12) | (1 << 20), 0, 0x4444]
    # dcl_input_ps_siv linear noperspective v0.xy, position: interpolation 4 (bits 11-14), name 1
    + [0x64 | (4 << 11) | (4 << 24)] + masked(1, 0, X | Y) + [1]
    + instruction(0x5F, COVERAGE)                                                       # dcl_input vCoverage
    + instruction(0x68, [2])                                                            # dcl_temps 2
    + instruction(0x1C, masked(0, 0, X | Y) + swizzled(1, 0, 0x04))                     # ftou r0.xy, v0.xyxx
    + instruction(0x86, masked(0, 1, X) + COVERAGE)                                     # countbits r1.x, vCoverage.x
    + instruction(0xA4, masked(30, 0, X | Y | Z | W) + swizzled(0, 0, 0x54) + swizzled(0, 1, 0x00))   # store_uav_typed u0, r0.xyyy, r1.xxxx
    + instruction(0x3E, [])                                                             # ret
))
