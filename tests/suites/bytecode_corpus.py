#!/usr/bin/env python3
"""Rumi's DXBC front end over the DXBC programs embedded in fetched test sources.

vkd3d 2.1's tests/d3d12.c and Wine's dlls/d3d11/tests/d3d11.c hold their shaders as DXBC arrays
(`static const DWORD name[] = {...}`), many of them hand-written assembly the HLSL corpora never
produce (ubfe, ibfe, bfi, msad, ...). Each array that is a DXBC container is translated by
build/release/rumic (`rumic dxbc`) to MSL and to SPIR-V, as the layout corpus's plain path
translates. The test sources are read where tests/suites/fetch.py put them; nothing is copied.

  python3 tests/suites/bytecode_corpus.py [--keep DIR] [--compare DIR]

--keep keeps each program and its outputs; --compare checks a kept run's outputs byte for byte
against this one's (a front-end change meant to emit the same KIR, such as moving helpers between
modules, must leave them identical). Needs a Release build (yugoc build --release).
"""
import argparse
import os
import re
import struct
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

root = Path(__file__).resolve().parents[2]
rumic = root / "build/release/rumic"
SOURCES = [("vkd3d", root / "build/third_party/vkd3d/tests/d3d12.c"),
           ("wine", root / "build/third_party/wine/dlls/d3d11/tests/d3d11.c")]
parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("--jobs", type=int, default=os.cpu_count() or 8)
parser.add_argument("--keep", type=Path, help="keep each program and its outputs here")
parser.add_argument("--compare", type=Path, help="a kept run whose outputs must match this run's byte for byte")
args = parser.parse_args()
if not rumic.exists():
    sys.exit(f"bytecode_corpus: {rumic} is missing")

ARRAY = re.compile(r"static\s+const\s+DWORD\s+(\w+)\s*\[\s*\]\s*=\s*\{(.*?)\};", re.S)
WORD = re.compile(r"0x[0-9a-fA-F]+|\b\d+\b")


def programs():
    """(name, bytes) of each embedded DXBC container, named by source, order and array name."""
    for label, path in SOURCES:
        if not path.exists():
            sys.exit(f"bytecode_corpus: {path} is missing (tests/suites/fetch.py)")
        text = path.read_text(errors="replace")
        for k, match in enumerate(ARRAY.finditer(text)):
            body = re.sub(r"#if\s+0\b.*?#endif", "", match.group(2), flags=re.S)   # the HLSL kept beside it
            body = re.sub(r"/\*.*?\*/|//[^\n]*", "", body, flags=re.S)
            words = [int(w, 0) & 0xffffffff for w in WORD.findall(body)]
            if not words or words[0] != 0x43425844:   # 'DXBC'
                continue
            yield f"{label}.{k:03d}.{match.group(1)}", struct.pack(f"<{len(words)}I", *words)


def translate(item, out):
    name, data = item
    source = out / f"{name}.dxbc"
    source.write_bytes(data)
    results = []
    for target, extension in (("msl", "metal"), ("spirv", "spv")):
        produced = out / f"{name}.{extension}"
        run = subprocess.run([rumic, "dxbc", target, source, produced], capture_output=True, timeout=60)
        results.append("ok" if run.returncode == 0 and produced.exists() else "refused")
    return name, results


def main():
    items = list(programs())
    holder = None
    if args.keep:
        args.keep.mkdir(parents=True, exist_ok=True)
        out = args.keep
    else:
        holder = tempfile.TemporaryDirectory()
        out = Path(holder.name)
    with ThreadPoolExecutor(args.jobs) as pool:
        results = list(pool.map(lambda item: translate(item, out), items))
    counts = {}
    for _, pair in results:
        for target, status in zip(("msl", "spirv"), pair):
            counts[(target, status)] = counts.get((target, status), 0) + 1
    print(f"{len(items)} programs: MSL {counts.get(('msl', 'ok'), 0)} ok, {counts.get(('msl', 'refused'), 0)} refused; "
          f"SPIR-V {counts.get(('spirv', 'ok'), 0)} ok, {counts.get(('spirv', 'refused'), 0)} refused")
    failed = False
    if args.compare:
        differ, missing, compared = [], [], 0
        for name, _ in results:
            for extension in ("metal", "spv"):
                before, after = args.compare / f"{name}.{extension}", out / f"{name}.{extension}"
                if not before.exists() and not after.exists():
                    continue
                compared += 1
                if before.exists() != after.exists():
                    missing.append(after.name)
                elif before.read_bytes() != after.read_bytes():
                    differ.append(after.name)
        print(f"compared {compared} outputs with {args.compare}: {len(differ)} differ, {len(missing)} only on one side")
        for name in (differ + missing)[:40]:
            print(f"  {name}")
        failed = bool(differ or missing)
    if holder:
        holder.cleanup()
    sys.exit(1 if failed else 0)


main()
