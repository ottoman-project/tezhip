#!/usr/bin/env python3
"""A Direct3D sample's frames on Metal: how long they take, and where the GPU's time goes.

  python3 tests/perf/frame.py multithreading [--rounds 5] [--passes 12] base=DIR again=DIR new=build/release

Runs the sample (built by tests/samples/samples.py build NAME) offscreen with each release directory's libraries, its
presents not waiting for the display (TEZHIP_SAMPLES_UNPACED), and prints a frame's time: the best round's, which the sample's
runtime takes after its first tenth of the frames, its shaders compiled by then. Name the base twice to see the noise. With --passes, it then traces the last build with
Instruments' Metal System Trace and prints the GPU's busy time and encoders a frame, its clock states, and that many
encoders from the middle of the run. Needs Xcode.

Do not compare traces' GPU times between builds: the GPU lowers its clock when it has less to do, so a build that does less
may well look slower. A frame's time with the GPU kept busy has no such trouble."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ElementTree

root = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("sample")
parser.add_argument("builds", nargs="*", metavar="NAME=DIR", default=["new=build/release"])
parser.add_argument("--frames", type=int, default=2000)
parser.add_argument("--rounds", type=int, default=5)
parser.add_argument("--passes", type=int, default=0)
args = parser.parse_args()


def table(trace, name):
    """An exported table's rows, each a column's (text, formatted) by name; repeated values are references."""
    text = subprocess.run(["xcrun", "xctrace", "export", "--input", trace, "--xpath", f'/trace-toc/run/data/table[@schema="{name}"]'],
                          check=True, capture_output=True, text=True).stdout
    tree = ElementTree.fromstring(text)
    known = {e.get("id"): e for e in tree.iter() if e.get("id")}
    columns = [c.find("mnemonic").text for c in tree.iter("col")]
    for row in tree.iter("row"):
        cells = (known[e.get("ref")] if e.get("ref") else e for e in row)
        yield {name: (e.text, e.get("fmt")) for name, e in zip(columns, cells)}


how = subprocess.run([sys.executable, root / "tests/samples/samples.py", "how", args.sample], capture_output=True, text=True)
if how.returncode:
    parser.error(how.stderr)
program, folder, settings = json.loads(how.stdout)[args.sample]
if not Path(program).is_file():
    parser.error(f"{program} is missing: tests/samples/samples.py build {args.sample}")
builds = [build.split("=", 1) for build in args.builds]


def environment(directory, frames):
    return {"DYLD_LIBRARY_PATH": str(Path(directory).resolve()), "TEZHIP_SAMPLES_FRAMES": str(frames), "TEZHIP_SAMPLES_UNPACED": "1", **settings,
            **{f"TEZHIP_{api}_TARGET": "metal" for api in ("D3D9", "D3D11", "D3D12")}}


def milliseconds(directory, frames):
    result = subprocess.run([program], cwd=folder, env={**os.environ, **environment(directory, frames)}, check=True, capture_output=True, text=True)
    return float(re.search(r"tezhip-samples: ([\d.]+) ms a frame", result.stderr)[1])


frame = {name: float("inf") for name, _ in builds}
for _ in range(args.rounds):
    for name, directory in builds:
        frame[name] = min(frame[name], milliseconds(directory, args.frames))
for name, value in frame.items():
    print(f"{name}: {value:.3f} ms a frame ({value / frame[builds[0][0]] - 1:+.1%})")
if not args.passes:
    raise SystemExit

name, directory = builds[-1]
frames = 1000
with tempfile.TemporaryDirectory() as place:
    trace = f"{place}/frame.trace"
    subprocess.run(["xcrun", "xctrace", "record", "--template", "Metal System Trace", "--time-limit", "20s", "--output", trace,
                    *[word for k, v in environment(directory, frames).items() for word in ("--env", f"{k}={v}")], "--launch", "--", program],
                   cwd=folder, capture_output=True)
    intervals = [r for r in table(trace, "metal-gpu-intervals") if r["process"][1] and Path(program).name in r["process"][1] and r["state"][1] == "Active"]
    clocks = {}
    for r in table(trace, "gpu-performance-state-intervals"):
        state = r["gpu-performance-state"][1]
        clocks[state] = clocks.get(state, 0) + int(r["duration"][0]) / 1e6
encoders, busy, end = {}, 0, 0
for r in sorted(intervals, key=lambda r: int(r["start"][0])):
    start, length, stage = int(r["start"][0]), int(r["duration"][0]), r["channel-name"][1]
    busy += max(0, start + length - max(start, end))
    end = max(end, start + length)
    stages = encoders.setdefault(r["encoder-id"][0], {})
    stages[stage] = stages.get(stage, 0) + length
print(f"{name} traced: {busy / 1e6 / frames:.3f} ms of GPU time and {len(encoders) / frames:.1f} encoders a frame; clock "
      + ", ".join(f"{state} {length:.0f} ms" for state, length in clocks.items()))
for stages in list(encoders.values())[len(encoders) // 2:][:args.passes]:
    print("  " + ", ".join(f"{stage.lower()} {length / 1000:.0f} us" for stage, length in stages.items()))
