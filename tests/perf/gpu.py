#!/usr/bin/env python3
"""GPU time of shader shapes from real renderers through D3D11 on Metal, this build against another: compute shapes
(gpu.c, gpu.hlsl) and geometry and tessellation ones (stages.c, stages.hlsl).

  python3 tests/perf/gpu.py build/bench/src-<commit>/build/release [--rounds 3] [--only compute|stages]

The base runs before and after the new build in each round: "base again" is the floor. The base is a whole release directory: the
translator is a library of its own. Takes about a minute; run it with
nothing else using the GPU."""
import argparse, collections, os, pathlib, statistics, subprocess, sys, tempfile

root = pathlib.Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(root / "tests/d3d12"))
import fused  # noqa: E402
here = pathlib.Path(__file__).resolve().parent
parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("base", type=pathlib.Path)
parser.add_argument("--rounds", type=int, default=3)
parser.add_argument("--only", choices=["compute", "stages"])
args = parser.parse_args()
if not (args.base / "libtezhip_d3d11.dylib").exists(): parser.error(f"no libtezhip_d3d11.dylib in {args.base}")
new = root / "build/release"
shapes = []
with tempfile.TemporaryDirectory() as directory:
    def compile_shader(name, source, profile, entry):
        subprocess.run([root / "build/third_party/vkd3d-install/bin/vkd3d-compiler", "-x", "hlsl", "-b", "dxbc-tpf", "-p", profile, "-e", entry,
                        "-o", f"{directory}/{name}.{entry}.dxbc", here / source], check=True)
    for entry in ("blur", "bilateral", "copy", "inout_", "resolve", "nbody", "lights", "consts", "skin", "tiles", "cluster"):
        compile_shader("gpu", "gpu.hlsl", "cs_5_0", entry)
        # As fxc compiles by default: refactoring allowed, which vkd3d's compiler does not write.
        made = pathlib.Path(directory, f"gpu.{entry}.dxbc")
        made.write_bytes(fused.allow(made.read_bytes(), False))
    for entry in ("vs_particle", "vs_id", "vs_skin", "vs_corner", "gs_quad", "gs_fetch", "gs_face", "gs_through", "hs_main", "ds_sampled", "ds_loaded",
                  "ds_buffer", "ds_skin", "ps_main"):
        compile_shader("stages", "stages.hlsl", entry[:2] + "_5_0", entry)
    clients = [] if args.only == "stages" else ["gpu"]
    if args.only != "compute": clients.append("stages")
    for client in clients:
        subprocess.run(["clang", "-O1", "-w", "-I", root / "include", here / f"{client}.c", f"-L{new}", "-ltezhip_d3d11", f"-Wl,-rpath,{new}",
                        "-o", f"{directory}/{client}"], check=True)
    times = collections.defaultdict(list)
    for _ in range(args.rounds):
        for name, build in (("base", args.base), ("new", new), ("again", args.base)):
            for client in clients:
                out = subprocess.run([f"{directory}/{client}", directory], check=True, capture_output=True, text=True,
                                     env={**os.environ, "DYLD_LIBRARY_PATH": str(build.resolve())}).stdout
                for line in out.splitlines():
                    shape, median, _ = line.split()
                    if shape not in shapes: shapes.append(shape)
                    times[shape, name].append(float(median))
for shape in shapes:
    base, value, again = (statistics.median(times[shape, name]) for name in ("base", "new", "again"))
    print(f"{shape:12} base {base:.3f} new {value:.3f} base again {again:.3f} ms  {100 * (2 * value / (base + again) - 1):+.1f}%")
