#!/usr/bin/env python3
"""rumi.d3d_layout_stage through `rumic d3d`: D3D11 stages laid out for Tezhip's set machinery. Each stage's reflection must name its resources' sets,
bindings, kinds and registers exactly; the pixel stage's dynamic offsets must follow the vertex
stage's eight; the MSL must compile (when the Metal compiler is present) and the SPIR-V validate."""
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
scene = here.parent / "scene"

# (fixture, stage, reflection lines expected, MSL text expected)
CASES = [
    (here / "d3d_layout.ps.dxbc", "ps", [
        "stage fragment", "push 0", "direct 0",
        "resource set=1 binding=0 kind=6", "resource set=1 binding=1 kind=6", "resource set=1 binding=2 kind=6",
        "resource set=3 binding=0 kind=2", "resource set=3 binding=1 kind=2", "resource set=3 binding=2 kind=7",
        "resource set=3 binding=3 kind=2", "resource set=3 binding=4 kind=0", "resource set=3 binding=5 kind=0",
        # Bits 0-7 of set 0 (the vertex stage's offsets), then set 1's bindings 0-2: 0x700ff.
        "dynamic 459007 0",
        "register set=1 binding=0 b2", "register set=1 binding=1 b5", "register set=1 binding=2 b12",
        "register set=3 binding=0 t3", "register set=3 binding=1 t7", "register set=3 binding=2 t9",
        "register set=3 binding=3 t10", "register set=3 binding=4 s1", "register set=3 binding=5 s4",
    ], ["rumi_dynamic[8]", "rumi_dynamic[9]", "rumi_dynamic[10]", "[[buffer(27)]]", "[[buffer(29)]]"]),
    (here / "d3d_layout.vs.dxbc", "vs", [
        "stage vertex", "push 8", "direct 0",
        "resource set=0 binding=0 kind=6", "resource set=0 binding=1 kind=6",
        "input location=0 kind=0 components=4", "dynamic 3 0",
        "register set=0 binding=0 b2", "register set=0 binding=1 b12",
    ], ["rumi_dynamic[0]", "rumi_dynamic[1]", "[[buffer(26)]]"]),
    (here / "d3d_layout.cs.dxbc", "cs", [
        "stage compute", "push 0", "direct 1", "local 8 4 1",
        "resource set=0 binding=0 kind=6", "resource set=2 binding=0 kind=2", "resource set=2 binding=1 kind=7",
        "resource set=2 binding=2 kind=3", "dynamic 0 0",
        "register set=0 binding=0 b2", "register set=2 binding=0 t3", "register set=2 binding=1 u1", "register set=2 binding=2 u3",
    ], ["[[buffer(26)]]", "[[buffer(28)]]"]),
    # One constant buffer binds directly; the table holds t0 then s0.
    (scene / "tint.frag.dxbc", "ps", [
        "stage fragment", "push 0", "direct 2", "resource set=1 binding=0 kind=6", "resource set=3 binding=0 kind=2",
        "resource set=3 binding=1 kind=0", "dynamic 0 0",
        "register set=1 binding=0 b0", "register set=3 binding=0 t0", "register set=3 binding=1 s0",
    ], ["[[buffer(27)]]", "[[buffer(29)]]"]),
]

metal = shutil.which("xcrun") and subprocess.run(["xcrun", "-sdk", "macosx", "-f", "metal"], capture_output=True).returncode == 0
failures = []
with tempfile.TemporaryDirectory(prefix="tezhip-d3d-layout-") as work:
    for fixture, stage, expected, msl_text in CASES:
        name = f"{fixture.name} as {stage}"
        out = Path(work) / f"{fixture.stem}.{stage}.metal"
        run = subprocess.run([args.compiler, "d3d", "msl", fixture, out, stage], capture_output=True, text=True, timeout=30)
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
        spv = Path(work) / f"{fixture.stem}.{stage}.spv"
        run = subprocess.run([args.compiler, "d3d", "spirv", fixture, spv, stage], capture_output=True, text=True, timeout=30)
        if run.returncode:
            failures.append(f"{name}: rumic spirv failed: {run.stderr.strip()}")
        elif args.spirv_val:
            valid = subprocess.run([args.spirv_val, "--target-env", "vulkan1.0", spv], capture_output=True, text=True, timeout=30)
            if valid.returncode:
                failures.append(f"{name}: spirv-val: {(valid.stdout + valid.stderr).strip()}")
    # Shader model 5.1, D3D12's: register spaces (d3d12_spaces.hlsl, vkd3d-compiler
    # -p ps_5_1). D3D11's layout refuses it, as D3D11 does; Rumi's DXBC translation reads its ranges.
    spaces = here / "d3d12_spaces.ps.dxbc"
    refused = subprocess.run([args.compiler, "d3d", "msl", spaces, Path(work) / "spaces.metal", "ps"], capture_output=True, text=True, timeout=30)
    if refused.returncode == 0:
        failures.append("d3d12_spaces.ps.dxbc: D3D11's layout took a shader model 5.1 program")
    spv = Path(work) / "spaces.spv"
    run = subprocess.run([args.compiler, "dxbc", "spirv", spaces, spv], capture_output=True, text=True, timeout=30)
    if run.returncode:
        failures.append(f"d3d12_spaces.ps.dxbc: rumic dxbc spirv failed: {run.stderr.strip()}")
    elif args.spirv_val:
        valid = subprocess.run([args.spirv_val, "--target-env", "vulkan1.0", spv], capture_output=True, text=True, timeout=30)
        if valid.returncode:
            failures.append(f"d3d12_spaces.ps.dxbc: spirv-val: {(valid.stdout + valid.stderr).strip()}")
for failure in failures:
    print("FAIL:", failure)
print(f"{len(CASES)} stages, {len(failures)} failures")
raise SystemExit(1 if failures else 0)
