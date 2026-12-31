"""Compiles tests/d3d12/stencil_ref.c's stages with the pinned DXC (tests/suites/build_dxc.py): stencil_ref.vs.dxil,
stencil_ref.ps_ref.dxil and stencil_ref.ps_green.dxil."""
import pathlib
import subprocess

HERE = pathlib.Path(__file__).resolve().parent
DXC = HERE.parent.parent / "build/deps/dxc/bin/dxc"
for entry, profile, output in [("vs_main", "vs_6_0", "stencil_ref.vs.dxil"), ("ps_ref", "ps_6_0", "stencil_ref.ps_ref.dxil"),
                               ("ps_green", "ps_6_0", "stencil_ref.ps_green.dxil")]:
    subprocess.run([str(DXC), "-T", profile, "-E", entry, "-Fo", str(HERE / output), str(HERE / "stencil_ref.hlsl")],
                   check=True, stdout=subprocess.DEVNULL)
