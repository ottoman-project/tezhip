#!/usr/bin/env python3
"""Measure what Sascha Willems' Vulkan samples need from Tezhip, without running them.

Run `python3 tests/apps/fetch.py samples` and `yugoc build --release rumic` first.

Shaders: every sample's GLSL-built SPIR-V goes through `rumic stage msl` and
`rumic stage spirv`. The MSL is compiled with the Metal compiler and the SPIR-V
checked with spirv-val, as the shader suites do. A Rumi failure is named by the
instruction at the word it reports, from spirv-dis, so failures group by cause.

API: each sample's sources are scanned for the Vulkan commands, formats, extensions,
features and API version they name. The commands are compared with those Tezhip's
driver returns from its proc-address lookup (src/vulkan/entry.yugo). The shared base
library is reported once, since every sample links it. A static scan over-counts
(code on paths a run never takes) and under-counts (names built at run time); the
run-time census with the API dump layer settles both.

Writes build/apps/census/{shaders,api}.json and prints a summary.
"""
import argparse
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

root = Path(__file__).resolve().parents[2]
samples = root / "build/third_party/samples"
output = root / "build/apps/census"

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("--rumic", type=Path, default=root / "build/release/rumic")
parser.add_argument("--spirv-val", default=shutil.which("spirv-val"))
parser.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) // 2))
parser.add_argument("--top", type=int, default=12, help="rows per ranking in the summary")
args = parser.parse_args()
if not (samples / ".tezhip-fetch.json").is_file():
    sys.exit("census: the samples are missing; run python3 tests/apps/fetch.py samples")
if not args.rumic.is_file():
    sys.exit(f"census: {args.rumic} is missing; run yugoc build --release rumic")
work = output / "shaders"
work.mkdir(parents=True, exist_ok=True)


def first_line(text):
    for line in text.splitlines():
        if line.strip():
            return line.strip()
    return ""


def category(message):
    """The message without paths, numbers and quoted names, so like failures group."""
    message = re.sub(r"\S*/\S+", "<path>", message)
    message = re.sub(r"'[^']*'|\"[^\"]*\"", "<name>", message)
    return re.sub(r"\b\d+\b", "N", message)[:160]


def rumi_failure(spv, text):
    """The instruction rumic's ShaderError points at, as `kind detail: OpName operand`."""
    found = re.search(r"ShaderError\(kind: \.(\w+), detail: \.(\w+), word: (\d+), id: (\d+)\)", text)
    if not found:
        return "rumi: " + first_line(text)
    kind, detail, word, id = found.group(1), found.group(2), int(found.group(3)), int(found.group(4))
    where = f"id {id}" if id else "no word"
    if not shutil.which("spirv-dis"):
        return f"rumi: {kind} {detail}: {where}"
    listing = subprocess.run(["spirv-dis", "--offsets", "--no-color", "--raw-id", spv], capture_output=True,
                             text=True, timeout=60).stdout
    # Word 1 is the module's SPIR-V version; without a word, Rumi refused the stage.
    if word <= 1 and detail == "header" and (version := re.search(r"; Version: (\S+)", listing)):
        where = f"SPIR-V {version.group(1)}"
    elif not word and detail == "entry_point" and (model := re.search(r"OpEntryPoint (\w+)", listing)):
        where = f"{model.group(1)} stage"
    if word > 1:
        for line in listing.splitlines():
            code, _, offset = line.partition(";")
            if offset.strip().startswith("0x") and int(offset.strip(), 16) == 4 * word:
                words = code.split("=", 1)[-1].split()
                # The opcode, then what tells like instructions apart: an extended
                # instruction's name, or the first operand of a declaration.
                if words[0] == "OpExtInst" and len(words) > 3:
                    where = f"OpExtInst {words[3]}"
                elif words[0] in ("OpCapability", "OpExtension", "OpExecutionMode", "OpDecorate", "OpMemberDecorate",
                                  "OpTypeImage", "OpEntryPoint"):
                    where = " ".join(w for w in words[:3] if not w.startswith("%"))
                else:
                    where = words[0]
                break
    return f"rumi: {kind} {detail}: {where}"


def translate(spv):
    """{backend: None when it translated and checked, or the failure message}."""
    sample = spv.parent.name
    stem = f"{sample}.{spv.name}"
    result = {}
    msl = work / f"{stem}.metal"
    run = subprocess.run([args.rumic, "stage", "msl", spv, msl], capture_output=True, text=True, timeout=120)
    if run.returncode:
        result["msl"] = rumi_failure(spv, run.stderr)
    else:
        compiled = subprocess.run(["xcrun", "-sdk", "macosx", "metal", "-c", "-o", os.devnull, msl],
                                  capture_output=True, text=True, timeout=120)
        result["msl"] = None if compiled.returncode == 0 else "metal: " + first_line(
            re.sub(r"^\S+:\d+:\d+: ", "", compiled.stderr, flags=re.M))
    spirv = work / f"{stem}.spv"
    run = subprocess.run([args.rumic, "stage", "spirv", spv, spirv], capture_output=True, text=True, timeout=120)
    if run.returncode:
        result["spirv"] = rumi_failure(spv, run.stderr)
    elif args.spirv_val:
        checked = subprocess.run([args.spirv_val, "--target-env", "vulkan1.0", spirv], capture_output=True, text=True,
                                 timeout=120)
        result["spirv"] = None if checked.returncode == 0 else "spirv-val: " + first_line(checked.stderr or checked.stdout)
    else:
        result["spirv"] = None
    return sample, spv.name, result


shaders = sorted((samples / "shaders/glsl").glob("*/*.spv"))
with ThreadPoolExecutor(args.jobs) as pool:
    translated = list(pool.map(translate, shaders))
per_sample = defaultdict(dict)
for sample, name, result in translated:
    per_sample[sample][name] = result
(output / "shaders.json").write_text(json.dumps(per_sample, indent=1, sort_keys=True) + "\n")

# The API scan.
command = re.compile(r"\bvk[A-Z]\w+")
patterns = {
    "formats": re.compile(r"\bVK_FORMAT_(?!FEATURE_)[A-Z0-9_]+"),
    "extensions": re.compile(r"\bVK_[A-Z0-9]+_\w+_EXTENSION_NAME\b"),
    "features": re.compile(r"\b\w*[Ff]eatures\w*\s*(?:\.|->)\s*(\w+)\s*=\s*VK_TRUE"),
    "versions": re.compile(r"\bapiVersion\s*=\s*(VK_API_VERSION_\d_\d)"),
}
entry = (root / "src/vulkan/entry.yugo").read_text()
# The loader answers these itself, whatever the driver.
loader = {"vkGetInstanceProcAddr", "vkEnumerateInstanceLayerProperties", "vkEnumerateDeviceLayerProperties"}
tezhip = set(re.findall(r'named\(name, "(vk\w+)"\)', entry)) | loader


def scan(paths):
    text = "\n".join(path.read_text(errors="replace") for path in paths)
    found = {"commands": sorted(set(command.findall(text)))}
    for key, pattern in patterns.items():
        found[key] = sorted(set(pattern.findall(text)))
    return found


def sources(directory):
    return sorted(p for p in directory.rglob("*") if p.suffix in (".cpp", ".h", ".hpp", ".mm"))


base = scan(sources(samples / "base"))
api = {"tezhip_commands": sorted(tezhip), "base": base, "samples": {}}
for directory in sorted((samples / "examples").iterdir()):
    if directory.is_dir() and sources(directory):
        found = scan(sources(directory))
        found["missing"] = sorted(set(found["commands"]) - tezhip)
        api["samples"][directory.name] = found
(output / "api.json").write_text(json.dumps(api, indent=1) + "\n")

# Summary.
total = len(translated)
print(f"{len(per_sample)} samples, {total} SPIR-V shaders (GLSL builds); rumic {args.rumic.relative_to(root)}"
      + ("" if args.spirv_val else "; spirv-val not on PATH, SPIR-V not validated"))
for backend in ("msl", "spirv"):
    failures = Counter(category(r[backend]) for _, _, r in translated if r[backend])
    blocked = sorted({s for s, _, r in translated if r[backend]})
    print(f"\n{backend}: {total - sum(failures.values())}/{total} shaders pass; "
          f"{len(per_sample) - len(blocked)}/{len(per_sample)} samples have every shader passing")
    for message, count in failures.most_common(args.top):
        hit = sorted({s for s, _, r in translated if r[backend] and category(r[backend]) == message})
        print(f"  {count:4} shaders, {len(hit):3} samples  {message}")
missing_base = sorted(set(base["commands"]) - tezhip)
print(f"\nbase library: {len(base['commands'])} commands named, {len(missing_base)} not in Tezhip: "
      + " ".join(missing_base))
need = Counter(c for s in api["samples"].values() for c in s["missing"])
print(f"\ncommands samples name that Tezhip lacks, by samples naming them (base excluded):")
for name, count in need.most_common(args.top):
    print(f"  {count:4}  {name}")
for key in ("extensions", "formats", "features", "versions"):
    counts = Counter(x for s in api["samples"].values() for x in s[key])
    print(f"\n{key}, by samples naming them:")
    print("  " + ", ".join(f"{name} {count}" for name, count in counts.most_common(args.top)))
ready = sorted(s for s, found in api["samples"].items() if not found["missing"]
               and all(not r["msl"] for r in per_sample.get(s, {}).values()))
print(f"\nsamples naming no command Tezhip lacks beyond the base library, with every shader translating to MSL: "
      f"{len(ready)}\n  " + " ".join(ready))
print(f"\nDetails: {output.relative_to(root)}/shaders.json, api.json")
