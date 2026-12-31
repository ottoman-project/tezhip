#!/usr/bin/env python3
"""Compare warmed command recording and submission on the same Metal adapter."""
import argparse
import csv
import math
import os
from pathlib import Path
import random
import statistics
import subprocess
import sys

sys.dont_write_bytecode = True  # no __pycache__ beside the sources
from old_builds import count_lines, is_old, manifest, with_old_names  # noqa: E402

root = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--build", type=Path, default=root / "build/release")
parser.add_argument("--v1-icd", type=Path, help="also measure the original Kente Metal ICD")
parser.add_argument("--baseline-icd", type=Path,
                    help="also measure an earlier Tezhip Vulkan ICD manifest, such as an installed baseline")
parser.add_argument("--baseline-build", type=Path,
                    help="also measure every translated route from an earlier Release build directory, as ROUTE@base, "
                         "interleaved with the current build so machine drift affects both alike")
parser.add_argument("--baseline-host-vulkan", action="store_true",
                    help="with --baseline-build, also run vulkan-vulkan@base; the baseline needs the host Vulkan "
                         "target (M4 or later)")
parser.add_argument("--vulkan-icd", type=Path, default=Path("/opt/homebrew/opt/molten-vk/etc/vulkan/icd.d/MoltenVK_icd.json"),
                    help="host Vulkan driver for the Vulkan and Direct3D clients")
# discard and update write one D3D11 material buffer before every draw.
# materials alternates two pipelines every draw: D3D11 pixel shaders, or Vulkan pipelines
# sharing a three-binding set layout, one of which reads the set in the vertex stage.
# threads records the grid into --threads command lists on as many threads (D3D11: deferred
# contexts, executed on the immediate context). threads-tint draws it with the tint shader, each
# draw first writing a material buffer by a WRITE_DISCARD map on its deferred context (D3D11).
# dynamic draws the tint scene from one Vulkan set whose dynamic uniform buffer moves every draw
# (D3D12: a root CBV a draw, Metal alone).
# push draws it with each draw's tint in Vulkan push constants (D3D12: root constants).
# bindless draws push's scene from one update-after-bind set of 4,096 textures bound once a
# frame, each draw pushing its texture's index (descriptor indexing: MoltenVK and Tezhip on Metal).
# present draws the grid and presents a 64 x 64 DXGI swap chain after each frame's execution,
# its Present timed with the submission (D3D12; D3D9 presents its device's 32 x 32 back buffer).
# states9, ff, up, sprites and stateblock are Direct3D 9's own (tests/scene/tile.h): the grid with
# eight more Set* calls a draw, through fixed function, by DrawPrimitiveUP fans, from a dynamic buffer
# appended to, and with a state block applied a draw.
D3D9_SCENES = ("states9", "ff", "up", "sprites", "stateblock")
# The GL scene client (tests/gl/scene.c) draws batched, grid, tint, materials (a program switch a draw), present, and
# GL's own up (a client-array fan a draw) and sprites (glBufferSubData a draw into a buffer orphaned a frame), over
# Tezhip (gl-metal, gl-vulkan) and Apple's OpenGL (applegl: all but present).
GL_SCENES = ("batched", "grid", "tint", "materials", "up", "sprites", "present")
# Its GL 3.3 core client (tests/gl/scene3.c) draws the tint scene from uniform buffer ranges (ranges), written through
# mappings (mapped) and as instances (instanced), the grid from a vertex array a cell (vaos), and threads.
GL3_SCENES = ("ranges", "mapped", "vaos", "instanced")
parser.add_argument("--scene", choices=["batched", "grid", "tint", "discard", "update", "materials", "threads", "threads-tint", "dynamic",
                                        "push", "mixed", "bindless", "present", *D3D9_SCENES, *GL3_SCENES],
                    default="batched")
parser.add_argument("--threads", type=int, default=4, help="command lists and threads for --scene threads")
parser.add_argument("--routes", nargs="+", help="only these routes (d3d10-metal, d3d10-vulkan, d3d10fx-metal and d3d10fx-vulkan (the discard "
                    "scene through the effects framework), d3d8-metal, d3d8-vulkan, d3d9cells-metal and d3d9cells-vulkan "
                    "are measured only when named)")
parser.add_argument("--steady", action="store_true",
                    help="fail when a warmed frame creates native objects, outside the known cases below")
parser.add_argument("--runs", type=int, default=3)
parser.add_argument("--cold", type=int, metavar="N",
                    help="instead time N whole client runs per route at 256 draws: device and shader creation, "
                         "pipeline creation and every frame, from process start to the checked readback")
args = parser.parse_args()
if args.runs < 1:
    parser.error("--runs must be positive")

def command(route, count, trace=False):
    build = args.baseline_build if route.endswith("@base") else args.build
    route = route.removesuffix("@base")
    env = dict(os.environ)
    for key in ("TEZHIP_VALIDATE", "TEZHIP_D3D9_SYNC", "VK_INSTANCE_LAYERS", "MTL_DEBUG_LAYER", "MTL_DEBUG_LAYER_ERROR_MODE"):
        env.pop(key, None)
    env["TEZHIP_SCENE"] = args.scene
    env["TEZHIP_SCENE_THREADS"] = str(args.threads)
    env["TEZHIP_PACKET_COUNTS"] = "1" if trace else "0"
    shader = "tint" if args.scene in ("tint", "discard", "update", "dynamic", "push", "threads-tint") else "tile"
    scene = root / "tests/scene"
    # The Vulkan client's shaders: vertex, fragment, then any extra vertex shader.
    vulkan_shaders = ([scene / "tile.vert.spv", scene / "material.frag.spv"], [scene / "transform.vert.spv"]) \
        if args.scene in ("materials", "mixed") else ([scene / "push.vert.spv", scene / "push.frag.spv"], []) \
        if args.scene == "push" else ([scene / "push.vert.spv", scene / "push_bindless.frag.spv"], []) \
        if args.scene == "bindless" else ([scene / "tile.vert.spv", scene / f"{shader}.frag.spv"], [])
    if route == "metal":
        cmd = [build / "metal_tile", str(count)]
    elif route == "applegl":
        cmd = [build / ("gl3_scene_apple" if args.scene in (*GL3_SCENES, "threads") else "gl_scene_apple"), str(count)]
    elif route.startswith("gl-"):
        target = route.removeprefix("gl-")
        env["TEZHIP_GL_TARGET"] = target
        if target == "vulkan":
            env["VK_DRIVER_FILES"] = str(args.vulkan_icd.resolve(strict=True))
            env["TEZHIP_GL_UNFINISHED"] = "1"  # its GL 3.3 contexts
        cmd = [build / ("gl3_scene" if args.scene in (*GL3_SCENES, "threads") else "gl_scene"), str(count)]
    elif route.startswith("d3d"):
        frontend, target = route.split("-")
        # d3d9cells: the D3D9 client drawing as the D3D8 client does (TEZHIP_SCENE_CELLS), to time D3D8's layer.
        if frontend == "d3d9cells":
            frontend = "d3d9"
            env["TEZHIP_SCENE_CELLS"] = "1"
        env[f"TEZHIP_{frontend.upper()}_TARGET"] = target
        if target == "vulkan":
            env["VK_DRIVER_FILES"] = str(args.vulkan_icd.resolve(strict=True))
        scene = root / "tests/scene"
        if frontend == "d3d8":
            cmd = [build / "d8_scene", str(count)]
        elif frontend == "d3d9":
            d3d9_dir = root / "tests/d3d9"
            cmd = [build / "d9_scene", d3d9_dir / "tile.vs_main.d3dbc", d3d9_dir / f"tile.ps_{'tint' if shader == 'tint' else 'main'}.d3dbc",
                   str(count)]
            # d3d9cells draws the D3D8 client's Shader Model 1 programs.
            if env.get("TEZHIP_SCENE_CELLS") == "1":
                cmd[1:3] = [d3d9_dir / "tile_sm1.vs.d3dbc", d3d9_dir / f"tile_sm1.{'ps_tint' if shader == 'tint' else 'ps'}.d3dbc"]
        elif frontend in ("d3d11", "d3d10", "d3d10fx"):
            # d3d10fx: the D3D10 client drawing the discard scene through an effect (tests/d3d10/scene.fx).
            if frontend == "d3d10fx":
                if args.scene != "discard":
                    parser.error("d3d10fx routes draw the discard scene")
                frontend = "d3d10"
                env["TEZHIP_SCENE_EFFECT"] = str(root / "tests/d3d10/scene.fx.dxbc")
            # d3d10: the D3D10 client (tests/d3d10/scene.c), drawing D3D11's scenes through a Direct3D 10 device, whose
            # target is the D3D11 device's.
            if frontend == "d3d10":
                env["TEZHIP_D3D11_TARGET"] = target
            # It draws the same programs in their Shader Model 4 form (tests/d3d10/shaders.sh): Direct3D 10's devices take
            # no other.
            client = "d11_shaders" if frontend == "d3d11" else "d10_scene"
            shaders = scene if frontend == "d3d11" else scene.parent / "d3d10"
            cmd = [build / client, shaders / "tile.vert.dxbc", shaders / f"{shader}.frag.dxbc", str(count)]
            if args.scene == "materials":
                cmd.append(shaders / "tint.frag.dxbc")
        else:
            # The push and dynamic scenes take the material as root constants or a root CBV.
            signature = f"tint.{args.scene}.1_1.rootsig" if args.scene in ("push", "dynamic") else \
                f"{'tint' if args.scene == 'materials' else shader}.1_1.rootsig"
            cmd = [build / "d12_graphics", scene / signature, scene / "tile.vert.dxil", scene / f"{shader}.frag.dxil", str(count)]
            if args.scene == "materials":
                cmd.append(scene / "tint.frag.dxil")
    elif route == "vulkan":
        env["VK_DRIVER_FILES"] = str(args.vulkan_icd.resolve(strict=True))
        env.pop("TEZHIP_ADAPTER_CONTAINS", None)
        cmd = [build / "vulkan_tile", "native", *vulkan_shaders[0], str(count), *vulkan_shaders[1]]
    elif route == "vulkan-vulkan":
        # Tezhip's driver on host Vulkan, opening the same host driver directly.
        env["VK_DRIVER_FILES"] = str(manifest(build).resolve(strict=True))
        env["TEZHIP_VULKAN_TARGET"] = "vulkan"
        env["TEZHIP_HOST_VULKAN_DRIVER"] = str(args.vulkan_icd.resolve(strict=True))
        env["TEZHIP_ADAPTER_CONTAINS"] = "Tezhip Vulkan"
        cmd = [build / "vulkan_tile", "native", *vulkan_shaders[0], str(count), *vulkan_shaders[1]]
    else:
        driver = {"vulkan-metal": manifest(build), "vulkan-metal-baseline": args.baseline_icd,
                  "vulkan-metal-v1": args.v1_icd}[route]
        env["VK_DRIVER_FILES"] = str(driver.resolve(strict=True))
        # The original Kente's driver and an earlier one of --baseline-icd may name their adapters Kente Metal.
        env["TEZHIP_ADAPTER_CONTAINS"] = "Tezhip Metal" if route == "vulkan-metal" else "Metal"
        cmd = [build / "vulkan_tile", "native", *vulkan_shaders[0], str(count), *vulkan_shaders[1]]
    old = is_old(manifest(build)) or (route == "vulkan-metal-baseline" and is_old(args.baseline_icd))
    return cmd, with_old_names(env) if old else env

def sample(route, count, trace=False):
    cmd, env = command(route, count, trace)
    run = subprocess.run(cmd, env=env, text=True, capture_output=True, timeout=180)
    if run.returncode:
        if route == "vulkan-metal-v1" and "vkEndCommandBuffer(cmd) failed: -2" in run.stderr:
            return None
        sys.stderr.write(run.stderr)
        run.check_returncode()
    if trace:
        stderr = count_lines(run.stderr)
        def lines(kind):
            return [dict(x.split("=") for x in line.split()[1:]) for line in stderr.splitlines()
                    if line.startswith(kind + " ")]
        # Each submission reports a packet line per command list or buffer it carries.
        # Tezhip's targets also report, once per submission, the objects created since
        # the previous one (tezhip_target, after its packet lines) and the owners the
        # frontend retains for it (tezhip_owners). Earlier drivers report only packet
        # lines, one per submission.
        submissions, total, drawn = [], 0, 0
        grouped = any(line.startswith("tezhip_target ") for line in stderr.splitlines())
        for line in stderr.splitlines():
            fields = dict(x.split("=") for x in line.split()[1:])
            if line.startswith("tezhip_packets "):
                total, drawn = total + int(fields["total"]), drawn + int(fields["draws"])
                if not grouped:
                    submissions.append((total, drawn))
                    total, drawn = 0, 0
            elif line.startswith("tezhip_target "):
                submissions.append((total, drawn))
                total, drawn = 0, 0
        # Setup submissions draw nothing. The first frame warms up; the final frame
        # copies pixels to host memory.
        frames = [i for i, (packets, draws) in enumerate(submissions) if draws == count]
        packets = [submissions[i][0] for i in frames]
        # GL's flat inputs draw from a turned copy of the index buffer once 2,048 indices were drawn from it, in instanced's
        # second frame, which makes it and binds it once more (src/gl/draw.yugo's turned_copy).
        warm = 2 if args.scene == "instanced" and route.startswith("gl-") else 1
        if len(frames) != 12 or len(set(packets[warm:-1])) != 1:
            raise ValueError(f"unexpected packet counts from {route}: {packets}")
        created = [int(p["created"]) for p in lines("tezhip_target")]
        retained = [int(p["retained"]) for p in lines("tezhip_owners")]
        # Builds before these counters print neither line.
        if created or retained:
            if len(created) != len(submissions) or len(retained) != len(submissions):
                raise ValueError(f"unexpected target counts from {route}: {created} {retained}")
            # D3D12's present scene's present is a submission of its own after each frame, counted with it
            # (D3D9's Present submits the frame with it).
            following = 1 if args.scene == "present" and route.startswith("d3d12") else 0
            created = [sum(created[i:i + 1 + following]) for i in frames]
            retained = [retained[i] for i in frames]
        steady = max(created[warm:-1]) if created else ""
        return packets[warm], steady, retained[warm] if retained else ""
    rows = list(csv.reader(run.stdout.splitlines()))
    if len(rows) != 10 or any(len(row) != 4 or int(row[1]) != count for row in rows):
        raise ValueError(f"unexpected timing records from {route}")
    return [(int(row[2]), int(row[3])) for row in rows]

routes = ["metal", "vulkan", "vulkan-metal", "vulkan-vulkan", "d3d9-metal", "d3d9-vulkan", "d3d11-metal", "d3d11-vulkan", "d3d12-metal",
          "d3d12-vulkan"] + (["vulkan-metal-baseline"] if args.baseline_icd else []) + (["vulkan-metal-v1"] if args.v1_icd else [])
# The D3D9 client draws the batched, grid, scissor, tint and present scenes, and its own. The D3D8 client draws batched,
# grid and tint with a quad a cell, as the D3D9 client does as d3d9cells (tests/d3d8/scene.c): those routes are asked for.
if args.scene not in ("batched", "grid", "scissor", "tint", "present", *D3D9_SCENES):
    routes = [route for route in routes if not route.startswith("d3d9")]
if args.scene in D3D9_SCENES:
    routes = ["d3d9-metal", "d3d9-vulkan"]
if args.scene in ("discard", "update", "threads-tint"):
    routes = ["d3d11-metal", "d3d11-vulkan"]
elif args.scene == "materials":
    routes = ["vulkan", "vulkan-metal", "vulkan-vulkan", "d3d11-metal", "d3d11-vulkan", "d3d12-metal", "d3d12-vulkan"]
elif args.scene == "mixed":
    routes = ["vulkan", "vulkan-metal", "vulkan-vulkan"]
# D3D12's push (root constants) and dynamic (a root CBV a draw, which host Vulkan's pipelines refuse).
elif args.scene == "push":
    routes = ["vulkan", "vulkan-metal", "vulkan-vulkan", "d3d12-metal", "d3d12-vulkan"]
elif args.scene == "dynamic":
    routes = ["vulkan", "vulkan-metal", "vulkan-vulkan", "d3d12-metal"]
elif args.scene == "bindless":
    routes = ["vulkan", "vulkan-metal"]
elif args.scene == "present":
    routes = ["d3d12-metal", "d3d12-vulkan", "d3d9-metal", "d3d9-vulkan"]
elif args.scene == "threads":
    routes = ["vulkan", "vulkan-metal", "vulkan-vulkan", "d3d11-metal", "d3d11-vulkan", "d3d12-metal", "d3d12-vulkan"]
if args.scene in GL3_SCENES:
    routes = []
if args.scene in (*GL_SCENES, *GL3_SCENES, "threads"):
    routes += ["gl-metal", "gl-vulkan"] + ([] if args.scene == "present" else ["applegl"])
if not 1 <= args.threads <= 8:
    parser.error("--threads must be 1 to 8")
if args.routes:
    routes = args.routes
# The native Metal and Vulkan clients do not run Tezhip, so they have no baseline.
if args.baseline_build:
    routes += [route + "@base" for route in routes if route.startswith(("d3d", "gl-")) or route == "vulkan-metal" or
               (route == "vulkan-vulkan" and args.baseline_host_vulkan)]
# Warmed frames that still create native objects. Remove an entry when its fix
# lands; --steady fails if a listed case becomes steady or an unlisted one is not.
known_creations = set()
if args.cold:
    # Whole runs, interleaved across routes so drift affects all of them alike.
    import time
    walls = {route: [] for route in routes}
    order = list(routes)
    for _ in range(args.cold):
        rng = random.Random(len(walls[order[0]]))
        rng.shuffle(order)
        for route in order:
            cmd, env = command(route, 256)
            start = time.perf_counter()
            run = subprocess.run(cmd, env=env, text=True, capture_output=True, timeout=180)
            elapsed = time.perf_counter() - start
            if run.returncode:
                sys.stderr.write(run.stderr)
                run.check_returncode()
            walls[route].append(elapsed * 1000)
    out = csv.writer(sys.stdout)
    out.writerow(("scene", "route", "runs", "wall_median_ms", "wall_p95_ms"))
    for route in routes:
        ordered = sorted(walls[route])
        out.writerow((args.scene, route, len(ordered), round(statistics.median(ordered), 2),
                      round(ordered[math.ceil(.95 * len(ordered)) - 1], 2)))
    sys.exit(0)

counts = (1, 256, 4096) if args.scene == "batched" else (256, 4096) if args.scene in ("threads", "threads-tint") else (256,)
jobs = [(route, n) for n in counts for route in routes]
samples = {job: [] for job in jobs}
refused = set()
rng = random.Random(0)
for _ in range(args.runs):
    rng.shuffle(jobs)
    for route, n in jobs:
        frames = sample(route, n)
        if frames is not None:
            if (route, n) in refused:
                raise RuntimeError(f"inconsistent command-buffer refusal for {route} at {n} draws")
            samples[route, n].extend(frames)
        else:
            refused.add((route, n))
        if frames is None and samples[route, n]:
            raise RuntimeError(f"inconsistent command-buffer refusal for {route} at {n} draws")

out = csv.writer(sys.stdout)
def p95(values):
    ordered = sorted(values)
    return ordered[math.ceil(.95 * len(ordered)) - 1]

out.writerow(("scene", "route", "draws", "frames", "record_median_us", "record_p95_us", "submit_median_us",
              "submit_p95_us", "total_median_us", "total_p95_us", "stored_packets", "created_per_frame",
              "retained_per_frame", "status"))
unsteady = []
for (route, n), rows in sorted(samples.items()):
    if not rows:
        out.writerow((args.scene, route, n, 0, "", "", "", "", "", "", "", "", "",
                      "VK_ERROR_OUT_OF_DEVICE_MEMORY at vkEndCommandBuffer"))
        continue
    records, submissions = zip(*rows)
    totals = [r + s for r, s in rows]
    traced = route.startswith(("d3d", "gl-")) or route.removesuffix("@base") in ("vulkan-metal", "vulkan-vulkan", "vulkan-metal-baseline")
    # The GL threads scene submits from each of its contexts, so no submission holds a frame's draws to count by.
    traced = traced and not (args.scene == "threads" and route.startswith("gl-"))
    counts = sample(route, n, trace=True) if traced else ("", "", "")
    created = counts[1]
    if created != "" and (created != 0) != ((args.scene, route) in known_creations):
        unsteady.append(f"{route} at {n} draws created {created} objects per warmed frame")
    out.writerow((args.scene, route, n, len(rows), *(round(ns / 1000, 2) for ns in (
        statistics.median(records), p95(records), statistics.median(submissions), p95(submissions),
        statistics.median(totals), p95(totals))), *counts, "ok"))
if args.steady and unsteady:
    sys.exit("steady-state check: " + "; ".join(unsteady))
