#!/usr/bin/env python3
"""Compile both stages from the public shader ABI, then execute the indexed tile."""
import argparse
import shutil
import subprocess
import tempfile
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("compiler", type=Path)
parser.add_argument("client", type=Path)
parser.add_argument("format", choices=["spirv", "dxbc", "dxil"])
parser.add_argument("target", choices=["metal", "vulkan"])
parser.add_argument("--spirv-val", default=shutil.which("spirv-val"))
args = parser.parse_args()
fixtures = Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix="tezhip-tile-") as output:
    stages = []
    for stage in ("vert", "frag"):
        source = fixtures / f"tile.{stage}.{'spv' if args.format == 'spirv' else args.format}"
        destination = Path(output) / stage
        subprocess.run([args.compiler, args.format, "msl" if args.target == "metal" else "spirv",
                        source, destination], check=True, timeout=30)
        if args.target == "vulkan" and args.spirv_val:
            subprocess.run([args.spirv_val, "--target-env", "vulkan1.0", destination], check=True, timeout=30)
        stages.append(destination)
    argv = [args.client, "256", args.format, *stages] if args.target == "metal" else [
        args.client, "dxbc" if args.format != "spirv" else "native", *stages, "256"]
    subprocess.run(argv, check=True, timeout=60)
