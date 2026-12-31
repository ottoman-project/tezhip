"""Compiles tests/d3d12/pipelines.c's stages with the pinned DXC (tests/suites/build_dxc.py)."""
import pathlib
import subprocess

HERE = pathlib.Path(__file__).resolve().parent
DXC = HERE.parent.parent / "build/deps/dxc/bin/dxc"
for entry, profile in [("vs_main", "vs_6_0"), ("ps_color", "ps_6_0"), ("ps_bary", "ps_6_1"), ("ps_corner", "ps_6_1"), ("cs_none", "cs_6_0")]:
    subprocess.run([str(DXC), "-T", profile, "-E", entry, "-Fo", str(HERE / f"pipelines.{entry}.dxil"), str(HERE / "pipelines.hlsl")],
                   check=True, stdout=subprocess.DEVNULL)
