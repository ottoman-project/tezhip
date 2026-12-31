"""Writes two of tests/d3d11/msaa8.c's shaders that vkd3d's HLSL compiler refuses, from shader model 5's token format,
their output signature msaa8.ps_sample.dxbc's (one SV_Target). msaa8.ps_coverage.dxbc reads an SV_Coverage input:

    ps_5_0
    dcl_input vCoverage
    dcl_output o0.xyzw
    dcl_temps 1
    ushr r0.x, vCoverage.x, l(4)
    and r0.x, r0.x, l(1)
    utof o0.x, r0.x
    mov o0.yzw, l(0, 0, 0, 1.0)
    ret

msaa8.ps_raster.dxbc reads the rasterizer's sample count and sample 5's position (GetRenderTargetSampleCount and
GetRenderTargetSamplePosition, which vkd3d lacks):

    ps_5_0
    dcl_output o0.xyzw
    dcl_temps 1
    sample_info r0.x, rasterizer.x
    mul o0.x, r0.x, l(0.125)
    sample_pos r0.xy, rasterizer.xyxx, l(5)
    add o0.y, r0.x, l(0.5)
    mov o0.zw, l(0, 0, 0, 1.0)
    ret

msaa8.ps_texpos.dxbc reads an 8x texture's sample 5's position (GetSamplePosition, which vkd3d lacks):

    ps_5_0
    dcl_resource_texture2dms(8) (float,float,float,float) t0
    dcl_output o0.xyzw
    dcl_temps 1
    sample_pos r0.xy, t0.xyxx, l(5)
    add o0.x, r0.x, l(0.5)
    mov o0.yzw, l(0, 0, 0, 1.0)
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


def temp_mask(register, mask):
    return [0x2 | (mask << 4) | (1 << 20), register]


def temp_select(register, component):
    return [0x2 | (2 << 2) | (component << 4) | (1 << 20), register]


def output_mask(register, mask):
    return [0x2 | (mask << 4) | (2 << 12) | (1 << 20), register]


def immediate(value):
    return [0x1 | (4 << 12), value]


def write(name, body):
    program = [(0 << 16) | (5 << 4), 2 + len(body)] + body
    outputs = dict(dxbc.chunks((HERE / "msaa8.ps_sample.dxbc").read_bytes()))[b"OSGN"]
    shader = dxbc.container([(b"ISGN", struct.pack("<2I", 0, 8)), (b"OSGN", outputs),
                             (b"SHEX", struct.pack(f"<{len(program)}I", *program))])
    (HERE / f"msaa8.{name}.dxbc").write_bytes(shader)


RASTERIZER_X = [0x2 | (1 << 2) | (0x00 << 4) | (14 << 12)]      # rasterizer.xxxx: D3D10_SB_OPERAND_TYPE_RASTERIZER
RASTERIZER_XY = [0x2 | (1 << 2) | (0x04 << 4) | (14 << 12)]     # rasterizer.xyxx
TEXTURE_XY = [0x2 | (1 << 2) | (0x04 << 4) | (7 << 12) | (1 << 20), 0]   # t0.xyxx

write("ps_coverage", (
    instruction(0x5F, COVERAGE)                                                         # dcl_input vCoverage
    + instruction(0x65, output_mask(0, X | Y | Z | W))                                  # dcl_output o0.xyzw
    + instruction(0x68, [1])                                                            # dcl_temps 1
    + instruction(0x55, temp_mask(0, X) + COVERAGE + immediate(4))                      # ushr r0.x, vCoverage.x, l(4)
    + instruction(0x01, temp_mask(0, X) + temp_select(0, 0) + immediate(1))             # and r0.x, r0.x, l(1)
    + instruction(0x56, output_mask(0, X) + temp_select(0, 0))                          # utof o0.x, r0.x
    + instruction(0x36, output_mask(0, Y | Z | W) + [0x2 | (4 << 12), 0, 0, 0, 0x3F800000])   # mov o0.yzw, l(0, 0, 0, 1.0)
    + instruction(0x3E, [])                                                             # ret
))
write("ps_raster", (
    instruction(0x65, output_mask(0, X | Y | Z | W))                                    # dcl_output o0.xyzw
    + instruction(0x68, [1])                                                            # dcl_temps 1
    + instruction(0x6F, temp_mask(0, X) + RASTERIZER_X)                                 # sample_info r0.x, rasterizer.x
    + instruction(0x38, output_mask(0, X) + temp_select(0, 0) + immediate(0x3E000000))  # mul o0.x, r0.x, l(0.125)
    + instruction(0x6E, temp_mask(0, X | Y) + RASTERIZER_XY + immediate(5))            # sample_pos r0.xy, rasterizer.xyxx, l(5)
    + instruction(0x00, output_mask(0, Y) + temp_select(0, 0) + immediate(0x3F000000))  # add o0.y, r0.x, l(0.5)
    + instruction(0x36, output_mask(0, Z | W) + [0x2 | (4 << 12), 0, 0, 0, 0x3F800000])   # mov o0.zw, l(0, 0, 0, 1.0)
    + instruction(0x3E, [])                                                             # ret
))
write("ps_texpos", (
    # dcl_resource_texture2dms(8) t0: dimension 4 (bits 11-15), 8 samples (bits 16-22), float returns
    [0x58 | (4 << 11) | (8 << 16) | (4 << 24), (7 << 12) | (1 << 20), 0, 0x5555]
    + instruction(0x65, output_mask(0, X | Y | Z | W))                                  # dcl_output o0.xyzw
    + instruction(0x68, [1])                                                            # dcl_temps 1
    + instruction(0x6E, temp_mask(0, X | Y) + TEXTURE_XY + immediate(5))               # sample_pos r0.xy, t0.xyxx, l(5)
    + instruction(0x00, output_mask(0, X) + temp_select(0, 0) + immediate(0x3F000000))  # add o0.x, r0.x, l(0.5)
    + instruction(0x36, output_mask(0, Y | Z | W) + [0x2 | (4 << 12), 0, 0, 0, 0x3F800000])   # mov o0.yzw, l(0, 0, 0, 1.0)
    + instruction(0x3E, [])                                                             # ret
))
