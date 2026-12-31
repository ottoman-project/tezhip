#!/usr/bin/env python3
"""Steady D3D9, D3D11 and D3D12 frames on Metal below and past what Tezhip's caches and rings hold (limits.c, limits9.c, limits12.c), over builds.

  python3 tests/perf/limits.py old=DIR new=build/release [--rounds 3] [--only targets ...]

Each DIR is a whole release directory. Prints the median time a frame held the thread, in microseconds, whole and for each
item: an item should cost about the same at every size."""
import argparse, collections, os, pathlib, statistics, subprocess, tempfile

root = pathlib.Path(__file__).resolve().parents[2]
CASES = {"targets": (32, 60, 80, 160), "discard": (32, 100, 200, 400), "large": (1, 4, 16), "constants": (0, 4, 16), "textures": (500, 1000, 1500, 3000),
         "fresh": (100, 900, 1100, 3000, 10000), "views": (100, 1000), "queries": (1000, 4000, 9000), "predicated": (100, 1000, 3000), "states": (100, 1000, 3000), "lists": (8, 64, 500),
         "d:targets": (32, 60, 80, 160), "d:discard": (32, 200, 400), "d:large": (1, 4), "d:constants": (0, 16), "d:textures": (500, 1500, 3000),
         "d:fresh": (100, 3000), "d:kept": (100, 3000), "d:views": (100, 1000), "d:queries": (100, 1000), "d:states": (100, 1000, 3000),
         "9:same": (1, 4, 16, 100), "9:discard": (32, 400, 1000), "9:targets": (32, 60, 80, 160), "9:fresh": (100, 3000, 10000),
         "12:targets": (32, 60, 80, 160), "12:addresses": (100, 1000, 5000), "12:tables": (100, 1000, 5000), "12:states": (100, 1000, 3000),
         "12:barriers": (100, 1000, 5000), "12:buffers": (100, 1000, 5000), "12:indirect": (100, 1000), "12:queries": (100, 1000, 5000), "12:overlap": (100, 1000, 5000),
         "12:lists": (8, 64, 500), "12:executes": (8, 64, 250), "12:descriptors": (100, 5000), "12:made": (0, 1000, 20000)}
EACH = {"constants": 1000, "fresh": 200, "d:constants": 1000, "d:fresh": 200, "d:kept": 200, "9:fresh": 200, "12:made": 20}
parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("builds", nargs="+", metavar="NAME=DIR")
parser.add_argument("--rounds", type=int, default=3)
parser.add_argument("--only", nargs="+", choices=CASES, default=list(CASES))
args = parser.parse_args()
builds = [(name, pathlib.Path(path).resolve()) for name, path in (b.split("=", 1) for b in args.builds)]
for name, path in builds:
    # A copy of a build directory holds broken links, and its programs would load this checkout's libraries.
    for library in ("d3d9", "d3d11", "d3d12"):
        if not (path / f"libtezhip_{library}.dylib").exists(): raise SystemExit(f"{name}: no libtezhip_{library}.dylib in {path}")
times = collections.defaultdict(list)
with tempfile.TemporaryDirectory() as directory:
    directory = pathlib.Path(directory)
    for stage in ("vs", "ps", "ps_views"):
        subprocess.run([root / "build/third_party/vkd3d-install/bin/vkd3d-compiler", "-x", "hlsl", "-b", "dxbc-tpf", "-p", f"{stage[:2]}_5_0", "-e",
                        f"{stage}_main", "-o", directory / stage, root / "tests/perf/limits.hlsl"], check=True)
    link = root / "build/release"
    subprocess.run(["clang", "-O1", "-Wall", "-I", root / "include", root / "tests/perf/limits.c", f"-L{link}", "-ltezhip_d3d11", f"-Wl,-rpath,{link}",
                    "-o", directory / "limits"], check=True)
    subprocess.run(["clang", "-O1", "-w", "-fobjc-arc", "-I", root / "include", root / "tests/perf/limits9.c", root / "tests/vulkan/layer.m", "-framework",
                    "Metal", "-framework", "QuartzCore", "-framework", "Foundation", f"-L{link}", "-ltezhip_d3d9", f"-Wl,-rpath,{link}", "-o", directory / "limits9"], check=True)
    subprocess.run(["clang", "-O1", "-w", "-I", root / "include", "-I", root / "include/tezhip/stubs", "-I", link / "directx-headers",
                    root / "tests/perf/limits12.c", f"-L{link}", "-ltezhip_d3d12", f"-Wl,-rpath,{link}",
                    "-o", directory / "limits12"], check=True)
    for r in range(args.rounds):
        for name, build in builds[r % len(builds):] + builds[:r % len(builds)]:
            for case in args.only:
                for size in CASES[case]:
                    run = subprocess.run([directory / "limits9", case[2:], str(size)] if case[:2] == "9:" else [directory / "limits12", directory, case[3:], str(size)] \
                        if case[:3] == "12:" else [directory / "limits", directory, case, str(size)], capture_output=True, text=True,
                                         env={**os.environ, "DYLD_LIBRARY_PATH": str(build), "TEZHIP_D3D11_TARGET": "metal", "TEZHIP_D3D9_TARGET": "metal", "TEZHIP_D3D12_TARGET": "metal"})
                    if run.returncode: raise SystemExit(f"{name} {case} {size}: {run.returncode} {run.stderr[-500:]}")
                    times[case, size, name].append(float(run.stdout))
for case in args.only:
    for size in CASES[case]:
        for name, _ in builds:
            t = statistics.median(times[case, size, name])
            print(f"{case:15}{size:6} {name:8}{t:10.0f} us a frame {t / EACH.get(case, size):8.2f} an item")
