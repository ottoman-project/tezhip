#!/usr/bin/env python3
"""Rumi's DXIL front end over vkd3d's HLSL corpus.

Every vertex, pixel, compute, geometry, hull, domain, mesh and amplification shader of vkd3d 2.1's
tests/hlsl/*.shader_test files is compiled to DXIL by the pinned DXC (tests/suites/build_dxc.py)
as vkd3d's shader runner compiles it: Shader Model 6.0, or the file's `shader model >=` when
higher, with `-enable-16bit-types` where the file requires native 16-bit types. Shaders DXC
refuses are counted apart. Each compiled shader is then, by build/release/rumic:

  read      `rumic dxil-dump`: the LLVM IR reader parses the whole module, and its dump agrees
            with `dxc -dumpbin` (block labels, result numbers, opcodes, local operands and each
            dx.op call's opcode, line by line);
  translated `rumic dxil msl` and `dxil spirv` (vertex, pixel and compute stages): the MSL
            compiles with the Metal compiler and the SPIR-V passes spirv-val.

Arrays of descriptors take the D3D12 layout's fixed slots, which `rumic dxil` does not lay out:
their MSL is counted apart ("arrays unlaid"), as is Metal's compare-exchange, which reports to the
layout's fault buffer ("exchanges unlaid"); X6 runs both through the layout. Geometry,
hull and domain stages are checked as SPIR-V alone ("gs (spirv) ok" and so on): Metal takes them
through the layout a pipeline makes. Mesh and amplification stages, Metal's alone, are
checked as MSL through the D3D12 layout (`rumic d3d12 msl ... ms|as`) for a root signature
binding every register they may use ("ms (msl) ok", "as (msl) ok").

A shader that reads but does not translate is reported by the reason Rumi gives (refusals
counted by reason), as is time per shader against the DXBC path where vkd3d-compiler compiles
the same HLSL (--time).

  python3 tests/suites/dxil_corpus.py [--jobs N] [--keep DIR] [--read-only] [--only STEM...] [--time]

Needs build_dxc.py, and a Release build (yugoc build --release).
"""
import argparse
import collections
import concurrent.futures
import glob
import os
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

root = Path(__file__).resolve().parents[2]
dxc = root / "build/deps/dxc/bin/dxc"
vkd3d_compiler = root / "build/third_party/vkd3d-install/bin/vkd3d-compiler"
rumic = root / "build/release/rumic"
spirv_val = os.environ.get("SPIRV_VAL", str(Path.home() / ".homebrew/bin/spirv-val"))
parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("--jobs", type=int, default=os.cpu_count() or 8)
parser.add_argument("--keep", type=Path, help="keep each shader's HLSL, DXIL and outputs here")
parser.add_argument("--read-only", action="store_true", help="stop after the reader (no translation)")
parser.add_argument("--only", nargs="*", default=[], help="these .shader_test stems alone")
parser.add_argument("--time", action="store_true", help="time translation against the DXBC path")
parser.add_argument("--list", type=int, default=40, help="problems listed per status (default 40)")
args = parser.parse_args()
for tool in (dxc, rumic):
    if not tool.exists():
        sys.exit(f"dxil_corpus: {tool} is missing")

SECTIONS = {"vertex shader": "vs", "pixel shader": "ps", "compute shader": "cs", "geometry shader": "gs", "hull shader": "hs",
            "domain shader": "ds", "mesh shader": "ms", "amplification shader": "as"}
TRANSLATED = ("vs", "ps", "cs")
MODELS = ["6.0", "6.1", "6.2", "6.3", "6.4", "6.5", "6.6", "6.7", "6.8"]


def version(text):
    return tuple(int(part) for part in text.split("."))


def shaders():
    """(name, stage, model, 16-bit, HLSL) of each shader section, failing ones included. Each [require]
    section replaces the requirements before it, as vkd3d's runner applies them: a shader section is
    compiled at the lowest Shader Model 6 its requirements allow (None when they exclude SM 6), with
    native 16-bit types when they require them."""
    for path in sorted(glob.glob(str(root / "build/third_party/vkd3d/tests/hlsl/*.shader_test"))):
        stem = Path(path).stem
        if args.only and stem not in args.only:
            continue
        text = open(path, errors="replace").read()
        lowest, highest, sixteen = version("6.0"), version(MODELS[-1]), False
        current, body, k, in_require = None, [], 0, False
        for line in text.split("\n") + ["[end]"]:
            header = re.match(r"^\[([^\]]+)\]\s*$", line)
            if header:
                if current:
                    k += 1
                    if lowest <= highest and ".".join(map(str, lowest)) in MODELS:
                        yield f"{stem}.{k}", current, ".".join(map(str, lowest)), sixteen, "\n".join(body)
                words = header.group(1)
                in_require = words.strip() == "require"
                if in_require:
                    lowest, highest, sixteen = version("6.0"), version(MODELS[-1]), False
                name = re.sub(r"\(.*?\)", "", words).replace("-", " ").strip()
                name = re.sub(r"\s+(fail|todo|notimpl).*$", "", name).strip()
                current = SECTIONS.get(name)
                body = []
                continue
            if in_require:
                line = line.strip()
                m = re.match(r"shader model\s*(>=|<|=)\s*([0-9.]+)", line)
                if m:
                    op, value = m.group(1), version(m.group(2))
                    if op == ">=":
                        lowest = max(lowest, value)
                    elif op == "<":
                        # The highest model below `value`: 6.x less one, or none of SM 6.
                        highest = min(highest, (value[0], value[1] - 1) if value[0] == 6 and value[1] > 0 else (5, 9))
                    else:
                        lowest, highest = max(lowest, value), min(highest, value)
                if line == "native-16-bit":
                    sixteen = True
            elif current:
                body.append(line)


def run(command, **kwargs):
    return subprocess.run([str(c) for c in command], capture_output=True, text=True, errors="replace", **kwargs)


def last_line(text):
    lines = [l for l in text.strip().splitlines() if l.strip()]
    return lines[-1].strip() if lines else ""


def normalized(text):
    """Function bodies as (kind, values) lines: block labels (the entry's dropped), and each
    instruction's result slot, opcode name, local operand slots and a dx.op call's opcode."""
    lines, inside, first_label = [], False, True
    # A switch's cases, which llvm-dis lists on lines of their own, joined to it.
    text = re.sub(r"\[\n((?:\s+[^\n]*\n)*?)\s+\]", lambda m: "[ " + " ".join(m.group(1).split()) + " ]", text)
    for line in text.split("\n"):
        if line.startswith("define "):
            inside, first_label = True, True
            lines.append(("define", re.findall(r"@([\w.]+)", line)[:1]))
            continue
        if not inside:
            continue
        if line.startswith("}"):
            inside = False
            continue
        label = re.match(r"^; <label>:(\d+)", line)
        if label:
            if not first_label:
                lines.append(("label", [label.group(1)]))
            first_label = False
            continue
        if not line.startswith("  ") or line.strip().startswith(";"):
            continue
        first_label = False
        m = re.match(r"^\s+(?:%(\d+) = )?(\w+)", line)
        if not m:
            continue
        result, op = m.groups()
        rest = line[m.end():].split(", !")[0]
        refs = re.findall(r"%(\d+)\b", rest)
        opcode = re.findall(r"@dx\.op\.[\w.]+\(i32 (\d+)", rest)
        lines.append((op, [result or "-"] + refs + opcode))
    return lines


def compare_dump(dxil, dump):
    """The reader's dump against `dxc -dumpbin`: the first difference, or ''."""
    listing = run([dxc, "-dumpbin", dxil])
    if listing.returncode:
        return "dxc -dumpbin failed"
    theirs, ours = normalized(listing.stdout), normalized(Path(dump).read_text(errors="replace"))
    for k in range(max(len(theirs), len(ours))):
        a = theirs[k] if k < len(theirs) else None
        b = ours[k] if k < len(ours) else None
        if a != b:
            return f"line {k}: dxc {a}, rumic {b}"
    return ""


ROOT = ("RootConstants(num32BitConstants=16, b0), DescriptorTable(CBV(b1, numDescriptors=7), SRV(t0, numDescriptors=16), "
        "UAV(u0, numDescriptors=8)), DescriptorTable(Sampler(s0, numDescriptors=8))")


def root_signature(directory):
    """A root signature binding the registers the corpus's mesh and amplification stages may use, compiled
    before the workers start (make_root_signature)."""
    return Path(directory) / "corpus.rootsig"


def make_root_signature(directory):
    source = Path(directory) / "corpus.rootsig.hlsl"
    source.write_text(f'#define RS "{ROOT}"\n')
    compiled = run([dxc, "-T", "rootsig_1_1", "-E", "RS", "-Fo", root_signature(directory), source])
    if compiled.returncode:
        sys.exit(f"dxil_corpus: the root signature does not compile: {compiled.stderr.strip()}")


def check(item, directory):
    name, stage, model, sixteen, source = item
    def at(extension):
        return Path(directory) / f"{name}.{extension}"
    hlsl, dxil = at("hlsl"), at("dxil")
    hlsl.write_text(source)
    profile = f"{stage}_{model.replace('.', '_')}"
    compile_args = [dxc, "-T", profile, "-E", "main", "-Qstrip_reflect", "-Qstrip_debug", "-flegacy-macro-expansion"]
    if sixteen:
        compile_args.append("-enable-16bit-types")
    if run(compile_args + ["-Fo", dxil, hlsl]).returncode:
        return name, "hlsl refused", "", 0.0, 0.0
    dump = run([rumic, "dxil-dump", dxil, at("ll")])
    if dump.returncode:
        # Refused as unsupported (a feature Tezhip lacks) or as malformed (a reader defect here).
        reason = last_line(dump.stderr)
        return name, "reader refused" if "unsupported" in reason else "unread", reason, 0.0, 0.0
    difference = compare_dump(dxil, at("ll"))
    if difference:
        return name, "misread", difference, 0.0, 0.0
    if args.read_only or (stage not in TRANSLATED and stage not in ("gs", "hs", "ds", "ms", "as")):
        return name, "read", "", 0.0, 0.0
    # Geometry, hull and domain stages reach Metal through a pipeline's layout (rumi.d3d12_side_stage:
    # mesh modules, Metal's tessellator), which `rumic dxil` does not make: their SPIR-V alone is
    # checked.
    if stage in ("ms", "as"):
        laid = run([rumic, "d3d12", "msl", dxil, root_signature(directory), at("metal"), stage])
        if laid.returncode:
            return name, "refused", re.sub(r"\bword: \d+", "word: N", last_line(laid.stderr)), 0.0, 0.0
        metal = run(["xcrun", "-sdk", "macosx", "metal", "-w", "-c", at("metal"), "-o", at("air")])
        if metal.returncode:
            return name, "msl error", metal.stderr.strip()[:400], 0.0, 0.0
        return name, f"{stage} (msl) ok", "", 0.0, 0.0
    if stage in ("gs", "hs", "ds"):
        spirv = run([rumic, "dxil", "spirv", dxil, at("spv")])
        if spirv.returncode:
            reason = last_line(spirv.stderr)
            return name, "refused", re.sub(r"\bword: \d+", "word: N", reason), 0.0, 0.0
        valid = run([spirv_val, at("spv")])
        if valid.returncode:
            return name, "spirv invalid", (valid.stdout + valid.stderr).strip()[:400], 0.0, 0.0
        return name, f"{stage} (spirv) ok", "", 0.0, 0.0
    started = time.perf_counter()
    translated = run([rumic, "dxil", "msl", dxil, at("metal")])
    elapsed = time.perf_counter() - started
    unlaid = None
    if translated.returncode:
        reason = last_line(translated.stderr)
        # Metal's compare-exchanges retry a bounded loop that reports to the layout's fault buffer
        # (Rumi's fixed slots), which `rumic dxil` does not lay out; X6 runs these through the
        # layout. Their SPIR-V is still checked.
        ll = open(at("ll"), errors="replace").read() if Path(at("ll")).exists() else ""
        if "id: 0)" not in reason or ("cmpxchg" not in ll and "atomicCompareExchange" not in ll):
            return name, "refused", re.sub(r"\bword: \d+", "word: N", reason), elapsed, 0.0
        unlaid = "exchanges unlaid"
    metal = run(["xcrun", "-sdk", "macosx", "metal", "-w", "-c", at("metal"), "-o", at("air")]) if not unlaid else None
    if metal and metal.returncode:
        # Arrays of descriptors take the D3D12 layout's fixed slots (rumi.d3d12_layout_stage),
        # which `rumic dxil` does not lay out; X6 runs these through the layout.
        if "RumiArray" not in metal.stderr:
            return name, "msl error", metal.stderr.strip()[:400], elapsed, 0.0
        unlaid = "arrays unlaid"   # their SPIR-V is still checked
    spirv = run([rumic, "dxil", "spirv", dxil, at("spv")])
    if spirv.returncode:
        return name, "spirv refused", last_line(spirv.stderr), elapsed, 0.0
    valid = run([spirv_val, at("spv")])
    if valid.returncode:
        return name, "spirv invalid", (valid.stdout + valid.stderr).strip()[:400], elapsed, 0.0
    if unlaid:
        return name, unlaid, "", elapsed, 0.0
    baseline = 0.0
    if args.time and vkd3d_compiler.exists():
        dxbc = at("dxbc")
        if run([vkd3d_compiler, "-x", "hlsl", "-p", f"{stage}_5_0", "-e", "main", hlsl, "-o", dxbc]).returncode == 0:
            started = time.perf_counter()
            if run([rumic, "dxbc", "msl", dxbc, at("dxbc.metal")]).returncode == 0:
                baseline = time.perf_counter() - started
    return name, "ok", "", elapsed, baseline


items = list(shaders())
directory = args.keep or Path(tempfile.mkdtemp(prefix="dxil_corpus."))
directory.mkdir(parents=True, exist_ok=True)
make_root_signature(directory)
counts, problems, reasons = collections.Counter(), collections.defaultdict(list), collections.Counter()
times, baselines = [], []
with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
    for name, status, detail, elapsed, baseline in pool.map(lambda item: check(item, directory), items):
        counts[status] += 1
        if status in ("unread", "misread", "reader refused", "msl error", "spirv refused", "spirv invalid", "refused"):
            problems[status].append(f"{name}: {detail}")
        if status == "refused":
            reasons[re.sub(r"word: [0-9]+", "word: N", detail)] += 1
        if status == "ok" and baseline > 0:
            times.append(elapsed)
            baselines.append(baseline)
for status in ("unread", "misread", "reader refused", "msl error", "spirv refused", "spirv invalid", "refused"):
    for p in sorted(problems[status])[:args.list]:
        print(f"{status}: {p}")
    if len(problems[status]) > args.list:
        print(f"{status}: ... and {len(problems[status]) - args.list} more")
if reasons:
    print("refusals by reason:")
    for reason, n in reasons.most_common(25):
        print(f"  {n:5d}  {reason}")
if times:
    print(f"time per shader (process, ok shaders with DXBC twins, {len(times)}): DXIL {1000 * sum(times) / len(times):.1f} ms, "
          f"DXBC {1000 * sum(baselines) / len(baselines):.1f} ms")
print(f"{len(items)} shaders: " + ", ".join(f"{v} {k}" for k, v in sorted(counts.items())))
print(f"kept in {directory}" if args.keep else "")
bad = counts["unread"] + counts["misread"] + counts["msl error"] + counts["spirv invalid"]
sys.exit(1 if bad else 0)
