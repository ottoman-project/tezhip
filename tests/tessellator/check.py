#!/usr/bin/env python3
"""Tezhip's tessellator (native/metal/tessellator_msl.h), which a geometry stage after tessellation
runs on Metal, against Microsoft's D3D11 fixed-function tessellator reference, as Mesa carries it:
a deterministic sweep (make_sweep.py: every domain, spacing and output over uniform, mixed,
tied, framed, culled, clamped and denormal factors) through the reference (oracle.cpp, a host
tool) and through Tezhip's kernels on Metal (metal_check.mm), compared point for point and index for
index, with Metal's safe and fast math, and with a capacity that drops patches.

The reference is test-only: compiled into the oracle alone, never linked, shipped or included by
Tezhip's sources (Tezhip's tessellator is ported from Kente v1's, written from the reference's
algorithm). Its two files are pinned below by SHA-256; --fetch downloads them from Mesa at the
pinned commit into the reference directory. Everything built goes under build/tools/tessellator.

usage: tests/tessellator/check.py [--reference DIR] [--fetch]
"""
import argparse
import hashlib
import os
import subprocess
import sys
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
HERE = os.path.join(ROOT, "tests", "tessellator")
OUT = os.path.join(ROOT, "build", "tools", "tessellator")
# Mesa's mesa-26.2.6 tag, as Kente v1 pinned it.
COMMIT = "8e87a503ebd91408c88596d1b9eeb5f4c0b2088d"
URL = "https://gitlab.freedesktop.org/mesa/mesa/-/raw/" + COMMIT + "/src/gallium/auxiliary/tessellator/"
FILES = {
    "tessellator.hpp": "14fcefcf31d9afbbd894e088f56b0c77f7c235f1fbe8a5043b295f7e05cecb8d",
    "tessellator.cpp": "c5c986fe2c31ccb674e6c980895d5adc93cd1d24990d9354b5e63a876355db36",
}
# A capacity of points and primitives below the sweep's batches' (up to 64 patches of up to 4225
# points and 8192 primitives), so some drop.
CAPACITY = "20000"
# Each case 2,500 times a batch, more patches than the scan's 1,024 threads, under a capacity
# that drops the larger cases' later patches.
REPEAT = "2500"
REPEATED_CAPACITY = "1048576"


def sha256(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def run(command):
    result = subprocess.run(command, capture_output=True, text=True)
    if result.returncode != 0:
        sys.stderr.write(result.stdout + result.stderr)
        sys.exit("check.py: " + " ".join(command[:2]) + " failed")
    return result.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--reference", default=os.path.join(ROOT, "build", "dependencies", "d3d11-reference-tessellator"))
    parser.add_argument("--fetch", action="store_true", help="download the pinned reference files first")
    args = parser.parse_args()
    os.makedirs(OUT, exist_ok=True)
    if args.fetch:
        os.makedirs(args.reference, exist_ok=True)
        for name in FILES:
            request = urllib.request.Request(URL + name, headers={"User-Agent": "tezhip-tessellator-check"})
            with urllib.request.urlopen(request, timeout=60) as response:
                data = response.read()
            with open(os.path.join(args.reference, name), "wb") as f:
                f.write(data)
    for name, digest in FILES.items():
        path = os.path.join(args.reference, name)
        if not os.path.exists(path):
            sys.exit(f"check.py: no {path}; run with --fetch, or --reference a directory holding Mesa {COMMIT}'s "
                     "src/gallium/auxiliary/tessellator/" + name)
        if sha256(path) != digest:
            sys.exit(f"check.py: {path} is not the pinned reference (sha256 {digest})")
    oracle = os.path.join(OUT, "oracle")
    metal = os.path.join(OUT, "metal_check")
    shim = os.path.join(HERE, "shim")
    run(["clang++", "-std=c++17", "-O1", "-w", "-I", shim, "-I", args.reference, "-c",
         os.path.join(args.reference, "tessellator.cpp"), "-o", os.path.join(OUT, "reference.o")])
    run(["clang++", "-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror", "-I", shim, "-I", args.reference, "-c",
         os.path.join(HERE, "oracle.cpp"), "-o", os.path.join(OUT, "oracle.o")])
    run(["clang++", os.path.join(OUT, "oracle.o"), os.path.join(OUT, "reference.o"), "-o", oracle])
    run(["clang++", "-std=c++17", "-fobjc-arc", "-O1", "-Wall", "-Werror", "-I", os.path.join(ROOT, "native", "metal"),
         os.path.join(HERE, "metal_check.mm"), "-framework", "Metal", "-framework", "Foundation", "-o", metal])
    sweep = os.path.join(OUT, "sweep.bin")
    expected = os.path.join(OUT, "reference.bin")
    run([sys.executable, os.path.join(HERE, "make_sweep.py"), sweep])
    run([oracle, sweep, expected])
    for extra in (["safe"], ["fast"], ["fast", CAPACITY], ["fast", REPEATED_CAPACITY, REPEAT]):
        line = run([metal, sweep, expected] + extra).strip()
        print(line)
        if " 0 differ" not in line or (extra[2:] and ", 0 dropped" in line):
            sys.exit("check.py: Tezhip's tessellator differs from the reference")
    print("tessellator: Tezhip's tessellator matches the D3D11 reference over the sweep")


if __name__ == "__main__":
    main()
