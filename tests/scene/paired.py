#!/usr/bin/env python3
"""Paired comparison of warmed recording and submission between Tezhip builds.

The machine runs other work, so plain medians drift by microseconds between runs. Each round
runs every build once per route, in an order rotated from round to round, and takes each run's
median recording and submission over its warmed frames. The report gives, per route and build,
the median over rounds of the difference from the first build listed. List the base build twice
(`base=DIR base2=DIR new=DIR`) to see the noise floor: base2's differences from base.

A build is a Release build directory (build/release of a checkout or of a base worktree made with
`git worktree add --detach build/bench/src-<sha> <sha>`, its build/toolchain linked to this one's
and built with `yugoc build --release`). Each run puts its build directory first on
DYLD_LIBRARY_PATH, so a copied variant build loads its own libraries. Commands match
tests/scene/benchmark.py's for the same route and scene.

  python3 tests/scene/paired.py --scene materials --routes d3d11-metal d3d11-vulkan --rounds 60 \\
      base=build/bench/src-66a7589/build/release base2=build/bench/src-66a7589/build/release new=build/release
"""
import argparse
import csv
import os
import statistics
import subprocess
import sys
from pathlib import Path

sys.dont_write_bytecode = True  # no __pycache__ beside the sources
from old_builds import is_old, manifest, with_old_names  # noqa: E402

root = Path(__file__).resolve().parents[2]
scene_dir = root / "tests/scene"
ROUTES = ["gl-metal", "gl-vulkan", "d3d10-metal", "d3d10-vulkan", "d3d10fx-metal", "d3d10fx-vulkan", "d3d8-metal", "d3d8-vulkan", "d3d9cells-metal", "d3d9cells-vulkan", "d3d9-metal", "d3d9-vulkan", "d3d11-metal", "d3d11-vulkan", "d3d12-metal", "d3d12-vulkan", "vulkan-metal", "vulkan-vulkan"]
parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("builds", nargs="+", metavar="NAME=DIR")
parser.add_argument("--scene", default="tint")
parser.add_argument("--routes", nargs="+", choices=ROUTES, default=["d3d11-metal"])
parser.add_argument("--rounds", type=int, default=60)
parser.add_argument("--draws", type=int, default=256)
parser.add_argument("--vulkan-icd", type=Path, default=Path("/opt/homebrew/opt/molten-vk/etc/vulkan/icd.d/MoltenVK_icd.json"))
args = parser.parse_args()
# NAME=DIR, or NAME=DIR,VAR=VALUE,... for a build run with variables of its own (one build locked and lock-free:
# new=build/release new_st=build/release,TEZHIP_SCENE_SINGLETHREADED=1).
builds = []
extra = {}
for item in args.builds:
    name, _, rest = item.partition("=")
    directory, *variables = rest.split(",")
    if not directory or not Path(directory).is_dir() or any("=" not in v for v in variables):
        parser.error(f"{item}: expected NAME=DIR[,VAR=VALUE...] with an existing build directory")
    builds.append((name, Path(directory).resolve()))
    extra[name] = dict(v.split("=", 1) for v in variables)


def command(route, build, name):
    """benchmark.py's command for `route` at --scene and --draws, run from `build` with entry `name`'s variables."""
    env = dict(os.environ)
    env.update(extra.get(name, {}))
    for key in ("TEZHIP_VALIDATE", "VK_INSTANCE_LAYERS", "MTL_DEBUG_LAYER", "MTL_DEBUG_LAYER_ERROR_MODE"):
        env.pop(key, None)
    env.update(TEZHIP_SCENE=args.scene, TEZHIP_PACKET_COUNTS="0", DYLD_LIBRARY_PATH=f"{build}:{env.get('DYLD_LIBRARY_PATH', '')}")
    shader = "tint" if args.scene in ("tint", "discard", "update", "dynamic", "push", "threads-tint") else "tile"
    count = str(args.draws)
    frontend, target = route.split("-")
    if frontend == "gl":
        env["TEZHIP_GL_TARGET"] = target
        if target == "vulkan":
            env["VK_DRIVER_FILES"] = str(args.vulkan_icd.resolve(strict=True))
            env["TEZHIP_GL_UNFINISHED"] = "1"  # its GL 3.3 contexts
        return [build / ("gl3_scene" if args.scene in ("ranges", "mapped", "vaos", "instanced", "threads") else "gl_scene"), count], env
    if frontend == "d3d8":
        env["TEZHIP_D3D8_TARGET"] = target
        if target == "vulkan":
            env["VK_DRIVER_FILES"] = str(args.vulkan_icd.resolve(strict=True))
        return [build / "d8_scene", count], env
    # d3d9cells: the D3D9 client drawing as the D3D8 client does (TEZHIP_SCENE_CELLS), to time D3D8's layer.
    if frontend == "d3d9cells":
        frontend = "d3d9"
        env["TEZHIP_SCENE_CELLS"] = "1"
    if frontend == "d3d9":
        env["TEZHIP_D3D9_TARGET"] = target
        if target == "vulkan":
            env["VK_DRIVER_FILES"] = str(args.vulkan_icd.resolve(strict=True))
        d3d9_dir = root / "tests/d3d9"
        # d3d9cells draws the D3D8 client's Shader Model 1 programs.
        if env.get("TEZHIP_SCENE_CELLS") == "1":
            return [build / "d9_scene", d3d9_dir / "tile_sm1.vs.d3dbc", d3d9_dir / f"tile_sm1.{'ps_tint' if shader == 'tint' else 'ps'}.d3dbc", count], env
        return [build / "d9_scene", d3d9_dir / "tile.vs_main.d3dbc", d3d9_dir / f"tile.ps_{'tint' if shader == 'tint' else 'main'}.d3dbc", count], env
    # d3d10fx: the D3D10 client drawing the discard scene through an effect (tests/d3d10/scene.fx).
    if frontend == "d3d10fx":
        frontend = "d3d10"
        env["TEZHIP_SCENE_EFFECT"] = str(root / "tests/d3d10/scene.fx.dxbc")
    if frontend in ("d3d10", "d3d11", "d3d12"):
        # The D3D10 client (tests/d3d10/scene.c) draws through a Direct3D 10 device, whose target is the D3D11 device's.
        env[f"TEZHIP_{'D3D11' if frontend == 'd3d10' else frontend.upper()}_TARGET"] = target
        if target == "vulkan":
            env["VK_DRIVER_FILES"] = str(args.vulkan_icd.resolve(strict=True))
        if frontend in ("d3d10", "d3d11"):
            # The D3D10 client draws the same programs in their Shader Model 4 form (tests/d3d10/shaders.sh): Direct3D 10's
            # devices take no other.
            client = "d11_shaders" if frontend == "d3d11" else "d10_scene"
            shaders = scene_dir if frontend == "d3d11" else root / "tests/d3d10"
            cmd = [build / client, shaders / "tile.vert.dxbc", shaders / f"{shader}.frag.dxbc", count]
            if args.scene == "materials":
                cmd.append(shaders / "tint.frag.dxbc")
        else:
            signature = f"tint.{args.scene}.1_1.rootsig" if args.scene in ("push", "dynamic") else \
                f"{'tint' if args.scene == 'materials' else shader}.1_1.rootsig"
            cmd = [build / "d12_graphics", scene_dir / signature, scene_dir / "tile.vert.dxil", scene_dir / f"{shader}.frag.dxil", count]
            if args.scene == "materials":
                cmd.append(scene_dir / "tint.frag.dxil")
        return cmd, env
    shaders = ([scene_dir / "tile.vert.spv", scene_dir / "material.frag.spv"], [scene_dir / "transform.vert.spv"]) \
        if args.scene in ("materials", "mixed") else ([scene_dir / "push.vert.spv", scene_dir / "push.frag.spv"], []) \
        if args.scene == "push" else ([scene_dir / "tile.vert.spv", scene_dir / f"{shader}.frag.spv"], [])
    env["VK_DRIVER_FILES"] = str(manifest(build).resolve(strict=True))
    if target == "vulkan":
        env.update(TEZHIP_VULKAN_TARGET="vulkan", TEZHIP_HOST_VULKAN_DRIVER=str(args.vulkan_icd.resolve(strict=True)),
                   TEZHIP_ADAPTER_CONTAINS="Tezhip Vulkan")
    else:
        env["TEZHIP_ADAPTER_CONTAINS"] = "Tezhip Metal"
    return [build / "vulkan_tile", "native", *shaders[0], count, *shaders[1]], env


def sample(route, build, name):
    """A run's median recording and submission (µs), or None when it gave no frames."""
    cmd, env = command(route, build, name)
    if is_old(manifest(build)):
        env = with_old_names(env)
    run = subprocess.run([str(c) for c in cmd], env=env, text=True, capture_output=True, timeout=180)
    if run.returncode:
        sys.stderr.write(f"{route} on {build}: exit {run.returncode}\n{run.stderr[-2000:]}")
        return None
    rows = [row for row in csv.reader(run.stdout.splitlines()) if len(row) == 4]
    if not rows:
        return None
    return statistics.median(int(r[2]) for r in rows) / 1000, statistics.median(int(r[3]) for r in rows) / 1000


differences = {(route, name): [] for route in args.routes for name, _ in builds}
absolute = {(route, name): [] for route in args.routes for name, _ in builds}
for round_ in range(args.rounds):
    shift = round_ % len(builds)
    order = builds[shift:] + builds[:shift]
    for route in args.routes:
        got = {name: sample(route, build, name) for name, build in order}
        first = got[builds[0][0]]
        if first is None or any(v is None for v in got.values()):
            continue
        for name, value in got.items():
            absolute[route, name].append(value)
            differences[route, name].append((value[0] - first[0], value[1] - first[1]))
    if (round_ + 1) % 10 == 0:
        print(f"  {round_ + 1} of {args.rounds} rounds", file=sys.stderr)

out = csv.writer(sys.stdout)
out.writerow(("scene", "route", "build", "rounds", "record_us", "submit_us", "record_diff_us", "submit_diff_us"))
for route in args.routes:
    for name, _ in builds:
        values, diffs = absolute[route, name], differences[route, name]
        if not values:
            out.writerow((args.scene, route, name, 0, "", "", "", ""))
            continue
        out.writerow((args.scene, route, name, len(values),
                      round(statistics.median(v[0] for v in values), 2), round(statistics.median(v[1] for v in values), 2),
                      round(statistics.median(d[0] for d in diffs), 2), round(statistics.median(d[1] for d in diffs), 2)))
