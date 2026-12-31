#!/usr/bin/env python3
"""Rumi's Direct3D 9 front end on damaged bytecode: every fixture truncated at each token, and
with single bits flipped (a fixed pseudo-random sample of positions, every bit of the first tokens), translated by
`rumic d3d9` for both targets. Each run must finish: translated, or refused with Rumi's error (exit 1). A crash,
a hang or any other exit fails the sweep."""
import argparse
import random
import subprocess
import sys
import tempfile
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("compiler", type=Path)
parser.add_argument("--flips", type=int, default=160, help="bit flips a fixture")
args = parser.parse_args()
root = Path(__file__).resolve().parents[2]
fixtures = sorted(list((root / "tests/d3d9").glob("*.d3dbc")) + list((root / "tests/shader").glob("d3d9_*.d3dbc")))
if not fixtures:
    sys.exit("no Direct3D 9 fixtures")

failures = []
runs = 0
generator = random.Random(9)
with tempfile.TemporaryDirectory(prefix="tezhip-d3d9-sweep-") as work:
    damaged = Path(work) / "damaged.d3dbc"
    out = Path(work) / "out"

    def translate(data, what):
        global runs
        damaged.write_bytes(data)
        for backend in ("msl", "spirv"):
            runs += 1
            try:
                run = subprocess.run([args.compiler, "d3d9", backend, damaged, out], capture_output=True, timeout=30)
            except subprocess.TimeoutExpired:
                failures.append(f"{what} ({backend}): timed out")
                return
            if run.returncode not in (0, 1):
                failures.append(f"{what} ({backend}): exit {run.returncode}")
                return

    for fixture in fixtures:
        data = fixture.read_bytes()
        tokens = len(data) // 4
        # Truncated after each token (the end token lost and more).
        for t in range(1, tokens):
            translate(data[:4 * t], f"{fixture.name} cut at token {t}")
        # Every bit of the first 6 tokens (version, first instructions), then a sample over the rest.
        positions = [(t, b) for t in range(min(tokens, 6)) for b in range(32)]
        positions += [(generator.randrange(tokens), generator.randrange(32)) for _ in range(args.flips)]
        for t, b in positions:
            flipped = bytearray(data)
            word = int.from_bytes(flipped[4 * t:4 * t + 4], "little") ^ (1 << b)
            flipped[4 * t:4 * t + 4] = word.to_bytes(4, "little")
            translate(bytes(flipped), f"{fixture.name} token {t} bit {b}")
        if len(failures) > 20:
            break
for failure in failures[:40]:
    print("FAIL:", failure)
print(f"{len(fixtures)} fixtures, {runs} translations, {len(failures)} failures")
raise SystemExit(1 if failures else 0)
