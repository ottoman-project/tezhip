#!/usr/bin/env python3
"""Compiles tests/d3d12/fused.hlsl for fused.c, plain and precise: fused.*.dxil with the pinned DXC (tests/suites/build_dxc.py)
and fused.*.dxbc with the pinned vkd3d-compiler (tests/suites/build_vkd3d.py), which writes neither of the things fxc does
that matter here: `dcl_globalFlags refactoringAllowed`, added to both, and the precise mask, set in every arithmetic
instruction of the precise one. fused.many.dxbc is its long program."""
import pathlib
import struct
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE))
import dxbc  # noqa: E402

ROOT = HERE.parent.parent
ARITHMETIC = {0: "add", 15: "dp2", 16: "dp3", 17: "dp4", 50: "mad", 56: "mul"}


def allow(data, precise):
    """The container `data` with refactoring allowed; its arithmetic precise if `precise`."""
    count, = struct.unpack_from("<I", data, 28)
    chunks = []
    for at in struct.unpack_from(f"<{count}I", data, 32):
        name, size = struct.unpack_from("<4sI", data, at)
        body = data[at + 8:at + 8 + size]
        if name in (b"SHDR", b"SHEX"):
            words = list(struct.unpack(f"<{size // 4}I", body))
            k = 2
            while k < len(words):
                if precise and words[k] & 0x7ff in ARITHMETIC: words[k] |= 0xf << 19
                k += words[k] >> 24 & 0x7f
            words[2:2] = [106 | 1 << 11 | 1 << 24]
            words[1] += 1
            body = struct.pack(f"<{len(words)}I", *words)
        chunks.append((name, body))
    return dxbc.container(chunks)


DXC = ROOT / "build/deps/dxc/bin/dxc"
VKD3D = ROOT / "build/third_party/vkd3d-install/bin/vkd3d-compiler"


def build(name, stage, entry, precise=False, refactoring=True):
    """fused.`name`.dxil and .dxbc: `entry` of fused.hlsl."""
    subprocess.run([DXC, "-T", f"{stage}_6_0", "-E", entry, *(["-DP=precise"] if precise else []), "-Fo", HERE / f"fused.{name}.dxil",
                    HERE / "fused.hlsl"], check=True)
    with tempfile.NamedTemporaryFile() as made:
        subprocess.run([VKD3D, "-x", "hlsl", "-b", "dxbc-tpf", "-p", f"{stage}_5_0", "-e", entry, "-o", made.name, HERE / "fused.hlsl"], check=True)
        data = pathlib.Path(made.name).read_bytes()
        (HERE / f"fused.{name}.dxbc").write_bytes(allow(data, precise) if refactoring else data)


if __name__ == "__main__":
    build("plain", "cs", "main")
    build("precise", "cs", "main", precise=True)
    build("cover", "vs", "cover", refactoring=False)
    build("pixel", "ps", "pixel")
    build("pixel_precise", "ps", "pixel", precise=True)
    build("depth", "ps", "depth")
    subprocess.run([VKD3D, "-x", "hlsl", "-b", "dxbc-tpf", "-p", "cs_5_0", "-e", "many", "-o", HERE / "fused.many.dxbc", HERE / "fused.hlsl"],
                   check=True)
