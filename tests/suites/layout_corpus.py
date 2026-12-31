#!/usr/bin/env python3
"""Rumi's D3D11 layout (rumi.d3d_layout_stage) over vkd3d's HLSL corpus.

Every vertex, pixel, compute, geometry, hull and domain shader of vkd3d 2.1's
tests/hlsl/*.shader_test files that is not marked to fail is compiled to DXBC (shader model 5.0) by the pinned vkd3d-compiler. Each is then
translated twice by build/release/rumic: as D3D stages translate today (`rumic dxbc`) and as
the D3D11 frontend lays them out (`rumic d3d`), for Metal and for host Vulkan. A laid-out stage's
MSL must compile with the Metal compiler (at its default language version, as Tezhip compiles) and its SPIR-V must pass spirv-val, and the layout must
accept every shader today's translation accepts. Geometry, hull and domain shaders are laid out as
SPIR-V alone, which must pass spirv-val. Shaders vkd3d-compiler refuses are counted apart.

  python3 tests/suites/layout_corpus.py [--jobs N] [--keep DIR] [--robust BITS]

Needs tests/suites/fetch.py and build_vkd3d.py, and a Release build (yugoc build --release).
"""
import argparse
import concurrent.futures
import glob
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[2]
compiler = root / "build/third_party/vkd3d-install/bin/vkd3d-compiler"
rumic = root / "build/release/rumic"
spirv_val = os.environ.get("SPIRV_VAL", str(Path.home() / ".homebrew/bin/spirv-val"))
parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("--jobs", type=int, default=os.cpu_count() or 8)
parser.add_argument("--keep", type=Path, help="keep each shader's HLSL, DXBC and outputs here")
parser.add_argument("--robust", type=int, default=0,
                    help="the layout policy's robust bits for the Metal translation (rumi.D3DLayoutPolicy.robust: 3 bounds accesses, "
                         "7 also adds samplers' LOD bias, as D3D11's Metal vertex and compute stages and biased pixel stages)")
args = parser.parse_args()
for tool in (compiler, rumic):
    if not tool.exists():
        sys.exit(f"layout_corpus: {tool} is missing")

SECTIONS = {"vertex shader": "vs", "pixel shader": "ps", "compute shader": "cs", "geometry shader": "gs", "hull shader": "hs",
            "domain shader": "ds"}
# Geometry, hull and domain stages are laid out as SPIR-V alone (Metal's pipelines take them as SPIR-V).
SPIRV_ALONE = ("gs", "hs", "ds")


def shaders():
    """(name, stage, HLSL) of each shader section expected to compile."""
    for path in sorted(glob.glob(str(root / "build/third_party/vkd3d/tests/hlsl/*.shader_test"))):
        stem = Path(path).stem
        current, body, k = None, [], 0
        for line in open(path, errors="replace").read().split("\n") + ["[end]"]:
            header = re.match(r"^\[([^\]]+)\]\s*$", line)
            if header:
                if current:
                    k += 1
                    yield f"{stem}.{k}", current, "\n".join(body)
                words = header.group(1)
                name = re.sub(r"\(.*?\)", "", words).replace("-", " ").strip()
                plain = name in SECTIONS
                current = SECTIONS[name] if plain else None
                body = []
                continue
            if current:
                body.append(line)


def run(command, **kwargs):
    return subprocess.run([str(c) for c in command], capture_output=True, text=True, errors="replace", **kwargs)


def check(item, directory):
    name, stage, source = item
    def at(extension):
        return Path(directory) / f"{name}.{extension}"
    hlsl, dxbc = at("hlsl"), at("dxbc")
    hlsl.write_text(source)
    if run([compiler, "-x", "hlsl", "-p", f"{stage}_5_0", "-e", "main", hlsl, "-o", dxbc]).returncode:
        return name, "hlsl refused", ""
    legacy = run([rumic, "dxbc", "msl", dxbc, at("legacy.metal")]).returncode == 0
    if stage in SPIRV_ALONE:
        spirv = run([rumic, "d3d", "spirv", dxbc, at("spv"), stage])
        if spirv.returncode:
            return name, "refused", spirv.stderr.strip().splitlines()[-1] if spirv.stderr.strip() else ""
        valid = run([spirv_val, "--target-env", "vulkan1.1", at("spv")])
        if valid.returncode:
            return name, "spirv invalid", (valid.stdout + valid.stderr).strip()[:400]
        return name, "ok (spirv)", ""
    laid = run([rumic, "d3d", "msl", dxbc, at("metal"), stage, *([str(args.robust)] if args.robust else [])])
    if laid.returncode:
        status = "regressed" if legacy else "refused"
        return name, status, laid.stderr.strip().splitlines()[-1] if laid.stderr.strip() else ""
    metal = run(["xcrun", "-sdk", "macosx", "metal", "-w", "-c", at("metal"), "-o", at("air")])
    if metal.returncode:
        return name, "msl error", metal.stderr.strip()[:400]
    spirv = run([rumic, "d3d", "spirv", dxbc, at("spv"), stage])
    if spirv.returncode:
        return name, "spirv refused", spirv.stderr.strip()[-300:]
    valid = run([spirv_val, at("spv")])
    if valid.returncode:
        return name, "spirv invalid", (valid.stdout + valid.stderr).strip()[:400]
    return name, "ok" if legacy else "ok (new)", ""


items = list(shaders())
directory = args.keep or Path(tempfile.mkdtemp(prefix="layout_corpus."))
directory.mkdir(parents=True, exist_ok=True)
counts, problems = {}, []
with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
    for name, status, detail in pool.map(lambda item: check(item, directory), items):
        counts[status] = counts.get(status, 0) + 1
        if status in ("regressed", "msl error", "spirv refused", "spirv invalid"):
            problems.append(f"{status}: {name}: {detail}")
for p in sorted(problems):
    print(p)
print(f"{len(items)} shaders: " + ", ".join(f"{v} {k}" for k, v in sorted(counts.items())))
sys.exit(1 if problems else 0)
