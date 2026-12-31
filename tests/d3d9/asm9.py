#!/usr/bin/env python3
"""A small Direct3D 9 shader assembler for Tezhip's fixtures: programs vkd3d-compiler does not
write (loops over integer constants, predication, subroutines, Shader Model 1's texture instructions), built as
tokens from Python calls. Run with no arguments, it writes the fixtures below into tests/d3d9.

Tokens follow the Direct3D 9 encoding: an instruction token (opcode, control in bits 16-23, the token count after
it in bits 24-27, predication in bit 28), then a destination (register, write mask in bits 16-19, result
modifier in bits 20-23), a predicate source when predicated, and sources (register, swizzle in bits 16-23,
modifier in bits 24-27, bit 13 for relative addressing, then its address token); a register's type splits
between bits 28-30 and 11-12."""
import struct
import sys
from pathlib import Path

TEMP, INPUT, CONST, TEXTURE, RASTOUT, ATTROUT, OUTPUT, CONSTINT, COLOROUT, DEPTHOUT, SAMPLER = range(11)
CONSTBOOL, LOOP, LABEL, PREDICATE = 14, 15, 18, 19
GT, EQ, GE, LT, NE, LE = 1, 2, 3, 4, 5, 6
SWIZZLES = {"x": 0, "y": 1, "z": 2, "w": 3}


def register(kind, index):
    return 0x80000000 | index | ((kind & 7) << 28) | ((kind & 0x18) << 8)


def swizzle(text):
    """'xyzw', 'x' (replicated), 'yx' (last repeated)."""
    lanes = [SWIZZLES[c] for c in text]
    lanes += [lanes[-1]] * (4 - len(lanes))
    return lanes[0] | lanes[1] << 2 | lanes[2] << 4 | lanes[3] << 6


def mask(text):
    return sum(1 << SWIZZLES[c] for c in text)


class Dst:
    def __init__(self, kind, index, lanes="xyzw", modifier=0):
        self.token = register(kind, index) | mask(lanes) << 16 | modifier << 20


class Src:
    def __init__(self, kind, index, lanes="xyzw", modifier=0, relative=None):
        """`relative`: (kind, index, lane) of the address register (Shader Model 2 and 3's address token)."""
        self.tokens = [register(kind, index) | swizzle(lanes) << 16 | modifier << 24 | (1 << 13 if relative else 0)]
        if relative:
            self.tokens.append(register(relative[0], relative[1]) | SWIZZLES[relative[2]] << 16)


class Program:
    def __init__(self, pixel, major, minor):
        self.major = major
        self.tokens = [(0xffff0000 if pixel else 0xfffe0000) | major << 8 | minor]

    def op(self, opcode, dst=None, *srcs, control=0, predicate=None):
        """Shader Model 1's instruction tokens give no length (their operands are counted by opcode)."""
        body = ([dst.token] if dst else []) + (predicate.tokens if predicate else []) + [t for s in srcs for t in s.tokens]
        length = len(body) if self.major >= 2 else 0
        self.tokens.append(opcode | control << 16 | length << 24 | (1 << 28 if predicate else 0))
        self.tokens += body
        return self

    def dcl(self, usage, index, kind, register_index, sampler_type=None):
        token = 0x80000000 | (sampler_type << 27 if sampler_type is not None else usage | index << 16)
        self.tokens += [31 | 2 << 24, token, register(kind, register_index) | 0xf << 16]
        return self

    def def_(self, index, *values):
        self.tokens += [81 | (5 << 24 if self.major >= 2 else 0), register(CONST, index) | 0xf << 16] + [struct.unpack("<I", struct.pack("<f", v))[0] for v in values]
        return self

    def defi(self, index, *values):
        self.tokens += [48 | 5 << 24, register(CONSTINT, index) | 0xf << 16] + [v & 0xffffffff for v in values]
        return self

    def defb(self, index, value):
        self.tokens += [47 | 2 << 24, register(CONSTBOOL, index) | 0xf << 16, 1 if value else 0]
        return self

    def end(self):
        self.tokens.append(0x0000ffff)
        return struct.pack(f"<{len(self.tokens)}I", *self.tokens)


MOV, ADD, MUL, MAD = 1, 2, 5, 4
CALL, CALLNZ, LOOP_OP, RET, ENDLOOP, LABEL_OP, REP, ENDREP = 25, 26, 27, 28, 29, 30, 38, 39
IF, IFC, ELSE, ENDIF, BREAK, BREAKC, SETP, BREAKP = 40, 41, 42, 43, 44, 45, 94, 96


def flow_pixel_shader():
    """tests/d3d9/flow.c's ps_3_0: c0-c7 summed over loop aL, i0 (c[aL]); 1 - sum when b0; green 1 when red > 0.5
    (if_gt); blue + 0.25 twice (rep i1, defi's 2); alpha 1 where green < 0.5 (setp_lt, predicated mov); red +
    0.25 in subroutine l0; a break_ge leaving a rep at its third pass (blue's quarter added once more)."""
    p = Program(True, 3, 0)
    p.dcl(10, 0, INPUT, 0)                       # dcl_color0 v0
    p.defi(1, 2, 0, 0, 0)
    p.defi(2, 8, 0, 0, 0)
    p.def_(8, 0, 0, 0, 0).def_(9, 1, 1, 1, 1).def_(10, 0.5, 0.5, 0.5, 0.5).def_(11, 0.25, 0.25, 0.25, 0.25)
    p.op(MOV, Dst(TEMP, 0), Src(CONST, 8))
    p.op(LOOP_OP, None, Src(LOOP, 0), Src(CONSTINT, 0))
    p.op(ADD, Dst(TEMP, 0), Src(TEMP, 0), Src(CONST, 0, relative=(LOOP, 0, "x")))
    p.op(ENDLOOP)
    p.op(IF, None, Src(CONSTBOOL, 0))
    p.op(ADD, Dst(TEMP, 0), Src(CONST, 9), Src(TEMP, 0, modifier=1))
    p.op(ENDIF)
    p.op(IFC, None, Src(INPUT, 0, "x"), Src(CONST, 10, "x"), control=GT)
    p.op(MOV, Dst(TEMP, 0, "y"), Src(CONST, 9, "y"))
    p.op(ENDIF)
    p.op(REP, None, Src(CONSTINT, 1))
    p.op(ADD, Dst(TEMP, 0, "z"), Src(TEMP, 0, "z"), Src(CONST, 11, "z"))
    p.op(ENDREP)
    # A rep of 8 whose break_ge leaves it once r1.x reaches 0.5: r1.x counts 0.25 a pass, so r0.z gains 0.25 once.
    p.op(MOV, Dst(TEMP, 1), Src(CONST, 8))
    p.op(REP, None, Src(CONSTINT, 2))
    p.op(BREAKC, None, Src(TEMP, 1, "x"), Src(CONST, 10, "x"), control=GE)
    p.op(ADD, Dst(TEMP, 1, "x"), Src(TEMP, 1, "x"), Src(CONST, 11, "x"))
    p.op(ENDREP)
    p.op(ADD, Dst(TEMP, 0, "z"), Src(TEMP, 0, "z"), Src(TEMP, 1, "x"))
    p.op(ADD, Dst(TEMP, 0, "z"), Src(TEMP, 0, "z"), Src(CONST, 11, "z", modifier=1))
    p.op(SETP, Dst(PREDICATE, 0, "x"), Src(INPUT, 0, "y"), Src(CONST, 10, "y"), control=LT)
    p.op(MOV, Dst(TEMP, 0, "w"), Src(CONST, 9, "w"), predicate=Src(PREDICATE, 0, "x"))
    p.op(CALL, None, Src(LABEL, 0))
    p.op(MOV, Dst(COLOROUT, 0), Src(TEMP, 0))
    p.op(RET)
    p.op(LABEL_OP, None, Src(LABEL, 0))
    p.op(ADD, Dst(TEMP, 0, "x"), Src(TEMP, 0, "x"), Src(CONST, 11, "x"))
    p.op(RET)
    return p.end()


LIT, DST, CRS, SGN, SINCOS = 16, 17, 33, 34, 37


def math_pixel_shader(opcode):
    """tests/d3d9/flow.c's arithmetic checks: one of lit, dst, crs, sgn and sincos (ps_3_0) on c0 and c1 into r0
    (starting as c2), then r0 * 0.5 + 0.5 for sgn, to the colour output."""
    p = Program(True, 3, 0)
    p.def_(3, 0.5, 0.5, 0.5, 0.5)
    p.op(MOV, Dst(TEMP, 0), Src(CONST, 2))
    if opcode == LIT:
        p.op(LIT, Dst(TEMP, 0), Src(CONST, 0))
    elif opcode == DST:
        p.op(DST, Dst(TEMP, 0), Src(CONST, 0), Src(CONST, 1))
    elif opcode == CRS:
        p.op(CRS, Dst(TEMP, 0, "xyz"), Src(CONST, 0), Src(CONST, 1))
    elif opcode == SGN:
        p.op(SGN, Dst(TEMP, 0), Src(CONST, 0), Src(TEMP, 1), Src(TEMP, 2))
        p.op(MAD, Dst(TEMP, 0), Src(TEMP, 0), Src(CONST, 3), Src(CONST, 3))
    else:
        p.op(SINCOS, Dst(TEMP, 0, "xy"), Src(CONST, 0, "x"))
    p.op(MOV, Dst(COLOROUT, 0), Src(TEMP, 0))
    return p.end()


TEXCOORD, TEXKILL, TEX, TEXBEM, CND, TEXDEPTH = 64, 65, 66, 67, 80, 87


def legacy_pixel_shader(name):
    """tests/d3d9/legacy.c's ps_1_x programs."""
    if name == "tex":            # ps_1_1: stage 0's texture
        p = Program(True, 1, 1)
        p.op(TEX, Dst(TEXTURE, 0))
        p.op(MOV, Dst(TEMP, 0), Src(TEXTURE, 0))
    elif name == "texcoord":     # ps_1_1: texture coordinates 0 as a colour
        p = Program(True, 1, 1)
        p.op(TEXCOORD, Dst(TEXTURE, 0))
        p.op(MOV, Dst(TEMP, 0), Src(TEXTURE, 0))
    elif name == "cnd":          # ps_1_1: c1 where c3's alpha is above 0.5, else c2
        p = Program(True, 1, 1)
        p.def_(1, 1, 0, 0, 1).def_(2, 0, 1, 0, 1)
        p.op(MOV, Dst(TEMP, 0, "w"), Src(CONST, 3))
        p.op(CND, Dst(TEMP, 0), Src(TEMP, 0, "w"), Src(CONST, 1), Src(CONST, 2))
    elif name == "clamp":        # ps_1_1: c3 (clamped to [-1, 1]) times 0.5
        p = Program(True, 1, 1)
        p.def_(4, 0.5, 0.5, 0.5, 0.5)
        p.op(MUL, Dst(TEMP, 0), Src(CONST, 3), Src(CONST, 4))
    elif name == "clamp_def":    # ps_1_1: def's constants clamped too: 2 (1) plus -0.75
        p = Program(True, 1, 1)
        p.def_(4, 2, 2, 2, 2).def_(5, -0.75, -0.75, -0.75, -0.75)
        p.op(ADD, Dst(TEMP, 0), Src(CONST, 4), Src(CONST, 5))
    elif name == "texdepth":     # ps_1_4: depth c0.r / c0.g (1 for a zero green), colour blue
        p = Program(True, 1, 4)
        p.def_(1, 0, 0, 1, 1)
        p.op(MOV, Dst(TEMP, 5), Src(CONST, 0))
        p.tokens.append(0x0000fffd)  # phase
        p.op(TEXDEPTH, Dst(TEMP, 5))
        p.op(MOV, Dst(TEMP, 0), Src(CONST, 1))
    elif name == "texbem":       # ps_1_1: stage 1 sampled at its coordinates moved by stage 0's red and green
        p = Program(True, 1, 1)
        p.op(TEX, Dst(TEXTURE, 0))
        p.op(TEXBEM, Dst(TEXTURE, 1), Src(TEXTURE, 0))
        p.op(MOV, Dst(TEMP, 0), Src(TEXTURE, 1))
    elif name == "texkill":      # ps_1_1: white where texture coordinates 0 are not negative
        p = Program(True, 1, 1)
        p.def_(0, 1, 1, 1, 1)
        p.op(TEXKILL, Dst(TEXTURE, 0))
        p.op(MOV, Dst(TEMP, 0), Src(CONST, 0))
    else:                        # ps_1_4: texld r0, t0; texcrd r1.rgb, t1; r0.rgb * r1.rgb
        p = Program(True, 1, 4)
        p.op(TEX, Dst(TEMP, 0), Src(TEXTURE, 0))
        p.op(TEXCOORD, Dst(TEMP, 1, "xyz"), Src(TEXTURE, 1))
        p.op(MUL, Dst(TEMP, 0, "xyz"), Src(TEMP, 0), Src(TEMP, 1))
    return p.end()


FIXTURES = {"flow.ps.d3dbc": flow_pixel_shader, "lit.ps.d3dbc": lambda: math_pixel_shader(LIT), "dst.ps.d3dbc": lambda: math_pixel_shader(DST),
            "crs.ps.d3dbc": lambda: math_pixel_shader(CRS), "sgn.ps.d3dbc": lambda: math_pixel_shader(SGN),
            "sincos.ps.d3dbc": lambda: math_pixel_shader(SINCOS)}
for _name in ("tex", "texcoord", "cnd", "clamp", "clamp_def", "texdepth", "texbem", "texkill", "texld"):
    FIXTURES[f"ps1_{_name}.ps.d3dbc"] = (lambda n: lambda: legacy_pixel_shader(n))(_name)

if __name__ == "__main__":
    here = Path(__file__).resolve().parent
    for name, build in FIXTURES.items():
        (here / name).write_bytes(build())
        print(f"wrote {name}", file=sys.stderr)
