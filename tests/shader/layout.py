#!/usr/bin/env python3
"""Translate Vulkan stages as the Vulkan frontend does and check their bindings.

Each case runs `rumic stage` on a vertex and a fragment fixture, compares the reflection
it prints, and has Metal compile both stages into a pipeline. msl_layout then reports where
Metal placed each argument-buffer member, which must be byte 8 * (2 * binding + part):
part 0 for a buffer or texture, part 1 for a sampler. The same stages are also emitted as
SPIR-V, validated with spirv-val when it is on PATH.
"""
import argparse
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("compiler", type=Path)
parser.add_argument("layout", type=Path)
parser.add_argument("--spirv-val", default=shutil.which("spirv-val"))
args = parser.parse_args()
fixtures = Path(__file__).resolve().parent.parent / "scene"

UNIFORM, COMBINED = 6, 1
TILE_VERT = ["stage vertex", "entry main", "push 0", "direct 0", "input location=0 kind=0 components=2"]

# name: (vertex, fragment, direct sets or None for the shader's own,
#        vertex reflection, fragment reflection, Metal layout)
CASES = {
    # Two sets: a combined image sampler, and a uniform buffer bound directly. The image
    # set is the layout the Metal ICD's tezhip_update_set writes.
    "tint": ("tile.vert", "tint.frag", None, TILE_VERT,
             ["stage fragment", "entry main", "push 0", "direct 2",
              f"resource set=0 binding=0 kind={COMBINED}", f"resource set=1 binding=0 kind={UNIFORM}"],
             ["fragment set 0 offset 0 texture", "fragment set 0 offset 8 sampler", "fragment set 1 direct"]),
    # One set {0: Material, 1: tile, 2: Transform} shared by both stages: each stage reads
    # its own bindings at their fixed bytes.
    "material": ("transform.vert", "material.frag", 0,
                 ["stage vertex", "entry main", "push 0", "direct 0", f"resource set=0 binding=2 kind={UNIFORM}",
                  "input location=0 kind=0 components=2"],
                 ["stage fragment", "entry main", "push 0", "direct 0",
                  f"resource set=0 binding=1 kind={COMBINED}", f"resource set=0 binding=0 kind={UNIFORM}"],
                 ["fragment set 0 offset 0 pointer", "fragment set 0 offset 16 texture",
                  "fragment set 0 offset 24 sampler", "vertex set 0 offset 32 pointer"]),
    # Created before its layout is known, transform.vert binds its only set directly.
    "transform": ("transform.vert", "tile.frag", None,
                  ["stage vertex", "entry main", "push 0", "direct 1", f"resource set=0 binding=2 kind={UNIFORM}",
                   "input location=0 kind=0 components=2"],
                  ["stage fragment", "entry main", "push 0", "direct 0", f"resource set=0 binding=0 kind={COMBINED}"],
                  ["fragment set 0 offset 0 texture", "fragment set 0 offset 8 sampler", "vertex set 0 direct"]),
    # Push constants read by both stages, 32 bytes.
    "push": ("push.vert", "push.frag", None,
             ["stage vertex", "entry main", "push 32", "direct 0", "input location=0 kind=0 components=2"],
             ["stage fragment", "entry main", "push 32", "direct 0", f"resource set=0 binding=0 kind={COMBINED}"],
             ["fragment push", "fragment set 0 offset 0 texture", "fragment set 0 offset 8 sampler", "vertex push"]),
}

failures = []


def check(name, actual, expected):
    if actual != expected:
        failures.append(f"{name}:\n  expected {expected}\n  actual   {actual}")


def stage(source, target, output, sets):
    argv = [args.compiler, "stage", target, fixtures / f"{source}.spv", output]
    if sets is not None:
        argv.append(str(sets))
    result = subprocess.run(argv, capture_output=True, text=True, timeout=30)
    if result.returncode != 0:
        failures.append(f"rumic stage {target} {source}: {result.stderr.strip()}")
        return None
    return result.stdout.splitlines()


with tempfile.TemporaryDirectory(prefix="tezhip-layout-") as scratch:
    out = Path(scratch)
    for name, (vertex, fragment, sets, vertex_info, fragment_info, layout) in CASES.items():
        stages = []
        for source, expected in ((vertex, vertex_info), (fragment, fragment_info)):
            msl = out / f"{name}.{source}.msl"
            check(f"{name} {source} reflection", stage(source, "msl", msl, sets), expected)
            spirv = out / f"{name}.{source}.spv"
            check(f"{name} {source} SPIR-V reflection", stage(source, "spirv", spirv, sets), expected[:3] + ["direct 0"] + expected[4:])
            if args.spirv_val and spirv.exists():
                subprocess.run([args.spirv_val, "--target-env", "vulkan1.0", spirv], check=True, timeout=30)
            stages.append(msl)
        if all(path.exists() for path in stages):
            result = subprocess.run([args.layout, *stages], capture_output=True, text=True, timeout=60)
            if result.returncode != 0:
                failures.append(f"{name}: msl_layout failed: {result.stderr.strip()}")
            else:
                check(f"{name} Metal layout", result.stdout.splitlines(), sorted(layout))

    # Where the fixed layout and Rumi's own order agree, the MSL is the same.
    for source in ("tile.vert", "tile.frag", "tint.frag"):
        fixed, own = out / f"fixed.{source}.msl", out / f"own.{source}.msl"
        stage(source, "msl", fixed, None)
        subprocess.run([args.compiler, "spirv", "msl", fixtures / f"{source}.spv", own], check=True, timeout=30)
        if fixed.read_bytes() != own.read_bytes():
            failures.append(f"{source}: the fixed layout changed MSL the layouts agree on")

    # A set the layout binds directly must hold only a uniform buffer where the shader reads it.
    refused = subprocess.run([args.compiler, "stage", "msl", fixtures / "material.frag.spv", out / "refused.msl", "1"],
                             capture_output=True, timeout=30)
    if refused.returncode != 1:
        failures.append(f"material.frag with set 0 direct: expected refusal, exit {refused.returncode}")

if failures:
    print("\n".join(failures), file=sys.stderr)
    sys.exit(1)
print(f"{len(CASES)} stage pairs: reflection and Metal layout match"
      + ("" if args.spirv_val else "; spirv-val not on PATH, SPIR-V not validated"))
