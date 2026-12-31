#!/usr/bin/env python3
"""The tessellation sweep (from Kente v1), deterministic, that the test-only oracle
(tests/tessellator/oracle.cpp) and Tezhip's tessellator (native/metal/tessellator_msl.h) both run. Each case is nine
little-endian words: the domain (0 triangle, 1 quad, 2 isoline), the partitioning (0 integer,
1 pow2, 2 fractional odd, 3 fractional even), the output primitive (0 point, 1 line, 2 triangle
clockwise, 3 counter-clockwise) and six factors' float bits (unused ones 1.0).
- Uniform factors: every factor one value, from culled (0, -1, NaN) through 1, 1 + 2^-16, small
  fractions, the odd and even integers and the clamps at 63 and 64, to past them (65, 100, inf).
- Mixed factors: each factor drawn from a list by a fixed linear congruential sequence, mostly up
  to 33 (so the outputs stay small), a few past 63, a few culled.
- Analytical cases: ties of the conversion to 16.16 (1 + 2^-17 rounds down to 1, 1 + 3 * 2^-17 up
  to 1 + 2^-15), and fractional odd partitioning's picture frame, forced by one factor past
  1 + 2^-17 (an edge's, or a quad's other inside factor's) onto an inside factor below it; and
  denormal factors (a GPU may flush them), a positive one kept and clamped, a negative one
  culled.
Usage: make_sweep.py <out>"""
import struct
import sys

def bits(x):
    return struct.unpack("<I", struct.pack("<f", x))[0]

NAN = 0x7fc00000
INF = 0x7f800000
UNIFORM = [0.0, -1.0, None, 0.5, 1.0, 1.0 + 2.0 ** -16, 1.25, 1.5, 1.999, 2.0, 2.5, 3.0, 3.3, 4.0, 4.5, 5.75, 7.0, 8.0, 9.9, 12.0,
    15.5, 16.0, 23.4, 31.25, 32.0, 47.6, 63.0, 63.5, 64.0, 65.0, 100.0, "inf"]
MIXED = [0.75, 1.0, 1.1, 1.5, 2.0, 2.2, 2.5, 3.0, 3.5, 3.99, 4.0, 4.01, 5.0, 5.5, 6.0, 6.75, 7.0, 8.0, 8.5, 9.0, 10.25, 11.0,
    12.5, 13.0, 15.0, 16.0, 17.5, 20.0, 24.0, 27.3, 31.0, 32.0, 33.0]
RARE = [63.0, 64.0, 70.0, 0.0, -2.0, None]
TIE_DOWN = 1.0 + 2.0 ** -17
TIE_UP = 1.0 + 3 * 2.0 ** -17
FRAMED = 1.0 + 2.0 ** -16
DENORMAL = "denormal"            # the least positive denormal, 2^-149
NEGATIVE_DENORMAL = "-denormal"
SPECIAL = [
    [[1.0, 1.0, 1.0, 0.5], [1.0, 1.0, FRAMED, 0.5], [1.0, 1.0, 1.0, 4.0], [TIE_DOWN] * 4, [TIE_UP] * 4, [TIE_DOWN, 1.0, 1.0, 2.5]],
    [[1.0, 1.0, 1.0, 1.0, 0.5, 3.5], [1.0, 1.0, 1.0, FRAMED, 0.5, 0.5], [1.0, 1.0, 1.0, 1.0, TIE_DOWN, TIE_DOWN], [TIE_UP] * 6,
        [2.0, 2.0, 2.0, 2.0, 0.5, 6.5], [1.0, 1.0, 1.0, 1.0, 5.0, 0.5]],
    [[TIE_DOWN, TIE_DOWN], [2.5, TIE_UP], [64.0, 0.5], [TIE_UP, 3.0]],
]
DENORMALS = [
    [[DENORMAL, 3.0, 2.5, DENORMAL], [3.0, NEGATIVE_DENORMAL, 2.0, 4.0]],
    [[DENORMAL, 2.0, 3.5, 4.0, DENORMAL, 5.0], [2.0, 2.0, NEGATIVE_DENORMAL, 2.0, 3.0, 3.0]],
    [[DENORMAL, 5.5], [3.0, DENORMAL], [NEGATIVE_DENORMAL, 4.0]],
]

def factor_bits(x):
    if x is None: return NAN
    if x == "inf": return INF
    if x == DENORMAL: return 0x00000001
    if x == NEGATIVE_DENORMAL: return 0x80000001
    return bits(x)

def main():
    out = bytearray()
    state = 0x4b454e54  # "KENT": the sequence's seed
    def draw():
        nonlocal state
        state = (state * 1103515245 + 12345) & 0x7fffffff
        return state
    count = 0
    for domain in range(3):
        outputs = [0, 2, 3] if domain < 2 else [0, 1]
        factors = 4 if domain == 0 else 6 if domain == 1 else 2
        for partitioning in range(4):
            cases = [[u] * factors for u in UNIFORM]
            for _ in range(120):
                case = []
                for _ in range(factors):
                    pick = draw()
                    case.append(RARE[pick % len(RARE)] if pick % 23 == 0 else MIXED[(pick >> 5) % len(MIXED)])
                cases.append(case)
            cases += SPECIAL[domain] + DENORMALS[domain]
            for n, case in enumerate(cases):
                output = outputs[n % len(outputs)]
                words = [domain, partitioning, output] + [factor_bits(x) for x in case] + [bits(1.0)] * (6 - factors)
                out += struct.pack("<9I", *words)
                count += 1
    with open(sys.argv[1], "wb") as f:
        f.write(out)
    print(f"make_sweep: {count} cases")

if __name__ == "__main__":
    main()
