#!/usr/bin/env python3
"""Record what vkcube and Sascha Willems' samples ask of a Vulkan driver at run time.

Each app runs for a few frames on a reference driver (MoltenVK by default) under
LunarG's API dump layer, and the dump is reduced to the commands it called, the
instance and device extensions and device features it enabled, the API version it
asked for, and the formats each command named. The commands are compared with those
Tezhip's driver returns from its proc-address lookup (src/vulkan/entry.yugo).

Run first:
  python3 tests/apps/fetch.py
  yugoc build --release vkcube_app
  cmake/ninja for the samples and the API dump layer

Every app opens a window for about a second. Writes build/apps/census/runtime/
<app>.txt (the dumps) and runtime.json, and prints a summary.
"""
import argparse
from collections import Counter, defaultdict
import json
import os
from pathlib import Path
import re
import subprocess
import sys

root = Path(__file__).resolve().parents[2]
output = root / "build/apps/census/runtime"

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("apps", nargs="*", help="apps to run: vkcube or sample names (default: all)")
parser.add_argument("--driver", type=Path, default=Path("/opt/homebrew/opt/molten-vk/etc/vulkan/icd.d/MoltenVK_icd.json"),
                    help="driver manifest the apps run on")
parser.add_argument("--loader", type=Path, default=Path("/opt/homebrew/opt/vulkan-loader/lib"),
                    help="directory of libvulkan.dylib, which vkcube opens by name")
parser.add_argument("--layer", type=Path, default=root / "build/apps/api-dump/layersvt",
                    help="directory of VkLayer_api_dump.json")
parser.add_argument("--vkcube", type=Path, default=root / "build/release/vkcube.app/Contents/MacOS/vkcube")
parser.add_argument("--samples", type=Path, default=root / "build/apps/samples/bin")
parser.add_argument("--frames", type=int, default=3)
parser.add_argument("--timeout", type=int, default=60, help="seconds per app")
parser.add_argument("--parse-only", action="store_true", help="summarize the dumps already in build/apps/census/runtime")
parser.add_argument("--top", type=int, default=15)
args = parser.parse_args()


def apps():
    found = {}
    if args.vkcube.is_file():
        found["vkcube"] = [args.vkcube, "--c", str(args.frames)]
    if args.samples.is_dir():
        for path in sorted(args.samples.iterdir()):
            if os.access(path, os.X_OK) and path.is_file():
                # Benchmark mode with no warm-up, ending after the given frames.
                found[path.name] = [path, "-b", "-bw", "0", "-br", "5", "-bfs", str(args.frames)]
    chosen = args.apps or list(found)
    if missing := [app for app in chosen if app not in found]:
        sys.exit(f"run_census: not built: {', '.join(missing)}")
    return {app: found[app] for app in chosen}


def run(app, argv):
    dump = output / f"{app}.txt"
    dump.unlink(missing_ok=True)
    env = dict(os.environ, VK_DRIVER_FILES=str(args.driver), VK_LAYER_PATH=str(args.layer),
               VK_INSTANCE_LAYERS="VK_LAYER_LUNARG_api_dump", VK_LOADER_LAYERS_DISABLE="~implicit~",
               VK_API_DUMP_LOG_FILENAME=str(dump), VK_API_DUMP_OUTPUT_RANGE=f"0-{args.frames - 1}",
               VK_API_DUMP_DETAILED="true", VK_API_DUMP_NO_ADDR="true", DYLD_LIBRARY_PATH=str(args.loader))
    try:
        result = subprocess.run(argv, env=env, cwd=argv[0].parent, capture_output=True, text=True, timeout=args.timeout)
        status = result.returncode
        log = (result.stdout + result.stderr)[-2000:]
    except subprocess.TimeoutExpired as expired:
        status = "timeout"
        log = ((expired.stdout or b"") + (expired.stderr or b"")).decode(errors="replace")[-2000:]
    (output / f"{app}.log").write_text(log)
    return status


call_line = re.compile(r"^(vk\w+)\(.*\) returns")
format_line = re.compile(r"\bformat:\s+VkFormat = (VK_FORMAT_\w+)")
extension_line = re.compile(r"ppEnabledExtensionNames\[\d+\]:\s+const char\* = \"(\w+)\"")
feature_line = re.compile(r"^\s+(\w+):\s+VkBool32 = 1\b")
version_line = re.compile(r"apiVersion:\s+uint32_t = \d+ \((\d+\.\d+)\.\d+\)")
# Calls whose formats are ones the app creates or draws with, not ones it queries.
creating = {"vkCreateImage", "vkCreateImageView", "vkCreateRenderPass", "vkCreateRenderPass2", "vkCreateRenderPass2KHR",
            "vkCreateSwapchainKHR", "vkCreateGraphicsPipelines", "vkCreateBufferView", "vkCmdBeginRendering",
            "vkCmdBeginRenderingKHR"}


def parse(dump):
    found = {"calls": Counter(), "instance_extensions": set(), "device_extensions": set(), "features": set(),
             "api_version": None, "formats": defaultdict(set)}
    call = None
    for line in dump.read_text(errors="replace").splitlines():
        if match := call_line.match(line):
            call = match.group(1)
            found["calls"][call] += 1
            continue
        if call == "vkCreateInstance":
            if match := extension_line.search(line):
                found["instance_extensions"].add(match.group(1))
            elif (match := version_line.search(line)) and found["api_version"] is None:
                found["api_version"] = match.group(1)
        elif call == "vkCreateDevice":
            if match := extension_line.search(line):
                found["device_extensions"].add(match.group(1))
            elif match := feature_line.match(line):
                found["features"].add(match.group(1))
        if call in creating and (match := format_line.search(line)) and match.group(1) != "VK_FORMAT_UNDEFINED":
            found["formats"][call].add(match.group(1))
    return {"calls": dict(found["calls"]), "instance_extensions": sorted(found["instance_extensions"]),
            "device_extensions": sorted(found["device_extensions"]), "features": sorted(found["features"]),
            "api_version": found["api_version"], "formats": {k: sorted(v) for k, v in sorted(found["formats"].items())}}


output.mkdir(parents=True, exist_ok=True)
record = output / "runtime.json"
results = json.loads(record.read_text()) if record.is_file() else {}
if not args.parse_only:
    for name, argv in apps().items():
        if not (args.layer / "VkLayer_api_dump.json").is_file():
            sys.exit(f"run_census: no API dump layer in {args.layer}")
        status = run(name, argv)
        results[name] = {"status": status}
        print(f"{name:32} {status}", flush=True)
for name in results:
    dump = output / f"{name}.txt"
    results[name].update(parse(dump) if dump.is_file() else {"calls": {}})
record.write_text(json.dumps(results, indent=1, sort_keys=True) + "\n")

entry = (root / "src/vulkan/entry.yugo").read_text()
# The loader answers these itself, whatever the driver.
loader = {"vkGetInstanceProcAddr", "vkEnumerateInstanceLayerProperties", "vkEnumerateDeviceLayerProperties",
          "vkEnumerateInstanceVersion"}
tezhip = set(re.findall(r'named\(name, "(vk\w+)"\)', entry)) | loader
ran = {name: r for name, r in results.items() if r.get("calls", {}).get("vkCreateDevice")}
failed = sorted(set(results) - set(ran))
print(f"\n{len(results)} apps, {len(ran)} created a device on {args.driver.name}"
      + (f"; no device: {' '.join(failed)}" if failed else ""))
lacking = {name: sorted(set(r["calls"]) - tezhip) for name, r in ran.items()}
need = Counter(c for calls in lacking.values() for c in calls)
print(f"\ncommands called that Tezhip lacks, by apps calling them:")
for name, count in need.most_common(args.top):
    print(f"  {count:4}  {name}")
for key, label in (("device_extensions", "device extensions enabled"), ("instance_extensions", "instance extensions enabled"),
                   ("features", "device features enabled"), ("api_version", "API version requested")):
    counts = Counter(x for r in ran.values() for x in (r[key] if isinstance(r[key], list) else [r[key]]))
    print(f"\n{label}, by apps:\n  " + ", ".join(f"{name} {count}" for name, count in counts.most_common(args.top)))
formats = Counter(f for r in ran.values() for f in set().union(*map(set, r["formats"].values())) if r["formats"])
print(f"\nformats created or drawn with, by apps:\n  " + ", ".join(f"{n} {c}" for n, c in formats.most_common(args.top)))
print(f"\nmissing commands per app, fewest first:")
for name, calls in sorted(lacking.items(), key=lambda item: (len(item[1]), item[0]))[:args.top]:
    print(f"  {name:28} {len(calls):3}  {' '.join(calls)}")
print(f"\nDetails: {record.relative_to(root)}")
