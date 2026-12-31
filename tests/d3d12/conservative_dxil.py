"""Compiles tests/d3d12/conservative.c's stages with the pinned DXC (tests/suites/build_dxc.py): conservative.vs.dxil,
conservative.ps_attr.dxil and conservative.ps_cover.dxil (SV_Coverage, which vkd3d's HLSL compiler refuses as an input)."""
import pathlib
import subprocess

HERE = pathlib.Path(__file__).resolve().parent
DXC = HERE.parent.parent / "build/deps/dxc/bin/dxc"
for entry, profile, output in [("vs_main", "vs_6_0", "conservative.vs.dxil"), ("ps_attr", "ps_6_0", "conservative.ps_attr.dxil"),
                               ("ps_cover", "ps_6_0", "conservative.ps_cover.dxil")]:
    subprocess.run([str(DXC), "-T", profile, "-E", entry, "-Fo", str(HERE / output), str(HERE / "conservative.hlsl")],
                   check=True, stdout=subprocess.DEVNULL)
