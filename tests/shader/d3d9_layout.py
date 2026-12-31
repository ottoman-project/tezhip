#!/usr/bin/env python3
"""rumi.d3d9_layout_stage through `rumic d3d9`: Direct3D 9 Shader Model 2 stages laid out for Tezhip's set
machinery. Each stage's reflection must name its resources' sets, bindings, kinds and
registers, its vertex inputs' usages and the constant rows it reads exactly; the MSL must compile (when the
Metal compiler is present) and the SPIR-V validate. Fixtures: tests/d3d9/fixtures.sh."""
import argparse
import shutil
import subprocess
import tempfile
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("compiler", type=Path)
parser.add_argument("--spirv-val", default=shutil.which("spirv-val"))
args = parser.parse_args()
here = Path(__file__).resolve().parent
d3d9 = here.parent / "d3d9"

# (fixture, reflection lines expected, MSL text expected)
CASES = [
    # Position and texture coordinate passed through; the half-pixel offset is the push block's 8 bytes.
    (d3d9 / "tile.vs_main.d3dbc", [
        "stage vertex", "push 8", "direct 0", "input location=0 kind=0 components=4", "input location=1 kind=0 components=4",
        "dynamic 0", "semantic usage=0 index=0 location=0", "semantic usage=5 index=0 location=1", "constants 0",
    ], ["[[user(locn0)]]", "[[position]]"]),
    # One combined sampler in set 3.
    (d3d9 / "tile.ps_main.d3dbc", [
        "stage fragment", "push 0", "direct 0", "resource set=3 binding=0 kind=1", "dynamic 0", "register set=3 binding=0 s0",
        "constants 0",
    ], ["[[user(locn0)]]", "sample("]),
    # c0 in set 1, bound directly (the frontend moves its offset to each draw's constants).
    (d3d9 / "tile.ps_tint.d3dbc", [
        "stage fragment", "push 0", "direct 2", "resource set=1 binding=0 kind=6", "resource set=3 binding=0 kind=1", "dynamic 0",
        "register set=1 binding=0 c0", "register set=3 binding=0 s0", "constants 1",
    ], ["[[buffer(27)]]"]),
    # A matrix by rows, a constant array read relatively (all 256 rows), def's literals, BLENDINDICES.
    (here / "d3d9_ops.vs.d3dbc", [
        "stage vertex", "push 8", "direct 1", "resource set=0 binding=0 kind=6", "input location=0 kind=0 components=4",
        "input location=2 kind=0 components=4", "input location=1 kind=0 components=4", "dynamic 0", "register set=0 binding=0 c0",
        "semantic usage=0 index=0 location=0", "semantic usage=3 index=0 location=1", "semantic usage=2 index=0 location=2",
        "constants 256",
    ], ["[[user(locn10)]]", "[[user(locn1)]]", "[[buffer(26)]]"]),
    # Flow control (tests/d3d9/asm9.py): c[aL] reads all 256 rows, and i0 and b0 add the integer and boolean rows
    # (bit 16).
    (d3d9 / "flow.ps.d3dbc", [
        "stage fragment", "push 0", "direct 2", "resource set=1 binding=0 kind=6", "dynamic 0", "register set=1 binding=0 c0",
        "constants 65792",
    ], ["[[buffer(27)]]"]),
    # Only def's literals: no constant block.
    (here / "d3d9_ops.ps.d3dbc", ["stage fragment", "push 0", "direct 0", "dynamic 0", "constants 0"], ["[[user(locn10)]]", "[[user(locn1)]]"]),
]

metal = shutil.which("xcrun") and subprocess.run(["xcrun", "-sdk", "macosx", "-f", "metal"], capture_output=True).returncode == 0
failures = []
with tempfile.TemporaryDirectory(prefix="tezhip-d3d9-layout-") as work:
    for fixture, expected, msl_text in CASES:
        name = fixture.name
        out = Path(work) / f"{fixture.stem}.metal"
        run = subprocess.run([args.compiler, "d3d9", "msl", fixture, out], capture_output=True, text=True, timeout=30)
        if run.returncode:
            failures.append(f"{name}: rumic failed: {run.stderr.strip()}")
            continue
        lines = [line for line in run.stdout.splitlines() if not line.startswith("entry ")]
        if lines != expected:
            failures.append(f"{name}: reflection\n  got      {lines}\n  expected {expected}")
        source = out.read_text()
        for text in msl_text:
            if text not in source:
                failures.append(f"{name}: the MSL lacks {text!r}")
        if metal:
            compiled = subprocess.run(["xcrun", "-sdk", "macosx", "metal", "-w", "-c", out, "-o", out.with_suffix(".air")],
                                      capture_output=True, text=True, timeout=120)
            if compiled.returncode:
                failures.append(f"{name}: the MSL does not compile:\n{compiled.stderr[:2000]}")
        spv = Path(work) / f"{fixture.stem}.spv"
        run = subprocess.run([args.compiler, "d3d9", "spirv", fixture, spv], capture_output=True, text=True, timeout=30)
        if run.returncode:
            failures.append(f"{name}: rumic spirv failed: {run.stderr.strip()}")
        elif args.spirv_val:
            valid = subprocess.run([args.spirv_val, "--target-env", "vulkan1.0", spv], capture_output=True, text=True, timeout=30)
            if valid.returncode:
                failures.append(f"{name}: spirv-val: {(valid.stdout + valid.stderr).strip()}")
    # Bytecode that is not Direct3D 9's is refused: vs_4_0's version token, then the end token.
    bad = Path(work) / "bad.d3dbc"
    bad.write_bytes(bytes([0, 4, 0xfe, 0xff, 0xff, 0xff, 0, 0]))
    if subprocess.run([args.compiler, "d3d9", "msl", bad, Path(work) / "bad.metal"], capture_output=True).returncode == 0:
        failures.append("a version 4.0 program was taken")
for failure in failures:
    print("FAIL:", failure)
print(f"{len(CASES)} stages, {len(failures)} failures")
raise SystemExit(1 if failures else 0)
