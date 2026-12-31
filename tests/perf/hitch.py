#!/usr/bin/env python3
"""How long the frame that first draws new materials takes through D3D11 and D3D9 on Metal (hitch.c, hitch.hlsl), over builds.

  python3 tests/perf/hitch.py base=DIR again=DIR new=build/release [--rounds 3] [--materials 16] [--api 11 9] [--launches 1] [--wait 2]

Each DIR is a whole release directory. Every build and round runs as a program with a bundle identifier of its own, as a game
does, so Metal gives it a small shader cache of its own, empty at first: programs without an identifier share one that test runs
grow to gigabytes, whose opening alone took the first frame 400 ms. With --launches 2 each runs again with the same materials, as a
game's second launch. --wait 0 draws as soon as the shaders are created, so the first frame waits for every compile, as a load does.
Prints medians, in milliseconds: how long the frame's draws held the thread, and how long until the GPU had done the frame."""
import argparse, collections, os, pathlib, shutil, statistics, subprocess, tempfile, time

root = pathlib.Path(__file__).resolve().parents[2]
here = pathlib.Path(__file__).resolve().parent
parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("builds", nargs="+", metavar="NAME=DIR")
parser.add_argument("--rounds", type=int, default=3)
parser.add_argument("--materials", type=int, default=16)
parser.add_argument("--api", nargs="+", type=int, choices=[11, 9], default=[11, 9])
parser.add_argument("--launches", type=int, default=1)
parser.add_argument("--wait", type=float, default=2)
args = parser.parse_args()
builds = [(name, pathlib.Path(path).resolve()) for name, path in (b.split("=", 1) for b in args.builds)]
source = (here / "hitch.hlsl").read_text()
semantics = {11: ("SV_Position", "SV_Target"), 9: ("POSITION", "COLOR")}
times = collections.defaultdict(list)
nonce = f"{1 + time.time_ns() // 1000 % 10**9 / 1e9:.9f}"
caches = pathlib.Path(subprocess.run(["getconf", "DARWIN_USER_CACHE_DIR"], check=True, capture_output=True, text=True).stdout.strip())
made = []
with tempfile.TemporaryDirectory() as directory:
    directory = pathlib.Path(directory)
    link = root / "build/release"
    compiles, failed = [], False
    for api in args.api:
        subprocess.run(["clang", "-O1", "-w", "-I", root / "include", "-c", here / "hitch.c", *(["-DHITCH9"] if api == 9 else []),
                        "-o", directory / f"hitch{api}.o"], check=True)
        model, kind = ("5_0", "dxbc-tpf") if api == 11 else ("3_0", "d3dbc")
        for k in range(args.materials):
            text = source.replace("MATERIAL", str(k)).replace("NONCE", nonce)
            text = text.replace("POSITION_OUT", semantics[api][0]).replace("COLOR_OUT", semantics[api][1])
            (directory / f"{api}.{k}.hlsl").write_text(text)
            for stage in ("vs", "ps"):
                if len(compiles) >= os.cpu_count(): failed |= compiles.pop(0).wait() != 0
                compiles.append(subprocess.Popen([root / "build/third_party/vkd3d-install/bin/vkd3d-compiler", "-x", "hlsl", "-b", kind,
                    "-p", f"{stage}_{model}", "-e", f"{stage}_main", "-o", directory / f"{stage}{api}.{k}", directory / f"{api}.{k}.hlsl"]))
    if any([c.wait() for c in compiles]) or failed: raise SystemExit("a material did not compile")
    time.sleep(1)
    try:
        for r in range(args.rounds):
            for name, build in builds[r % len(builds):] + builds[:r % len(builds)]:
                for api in args.api:
                    identifier = f"tezhip.hitch.{os.getpid()}.{r}.{name}.{api}"
                    made.append(caches / identifier)
                    plist, program = directory / "Info.plist", directory / identifier
                    plist.write_text(f"""<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0"><dict><key>CFBundleIdentifier</key><string>{identifier}</string></dict></plist>""")
                    extra = ["-fobjc-arc", root / "tests/vulkan/layer.m", "-framework", "Metal", "-framework", "QuartzCore", "-framework",
                             "Foundation"] if api == 9 else []
                    subprocess.run(["clang", "-w", directory / f"hitch{api}.o", *extra, f"-L{link}", f"-ltezhip_d3d{api}", f"-Wl,-rpath,{link}",
                                    f"-Wl,-sectcreate,__TEXT,__info_plist,{plist}", "-o", program], check=True)
                    for launch in range(args.launches):
                        out = subprocess.run([program, directory, str(args.materials), str(args.wait)], check=True, capture_output=True, text=True,
                            env={**os.environ, "DYLD_LIBRARY_PATH": str(build), "TEZHIP_D3D11_TARGET": "metal", "TEZHIP_D3D9_TARGET": "metal"}).stdout
                        for line in out.splitlines():
                            frame, drawn, done = line.split()
                            times[api, launch, frame, name].append((float(drawn), float(done)))
    finally:
        for path in made: shutil.rmtree(path, ignore_errors=True)
for api, launch in [(a, l) for a in args.api for l in range(args.launches)]:
    for frame in ("first", "blended", "again"):
        for name, _ in builds:
            drawn, done = (statistics.median(t[i] for t in times[api, launch, frame, name]) for i in (0, 1))
            print(f"D3D{api:<3}launch {launch + 1} {frame:9}{name:8} draws {drawn:8.2f}   done {done:8.2f} ms")
