"""Compiles tests/d3d12/mesh.c's stages with the pinned DXC (tests/suites/build_dxc.py):
mesh.ms.dxil, mesh_payload.ms.dxil (PAYLOAD), mesh_distances.ms.dxil (DISTANCES),
mesh.as.dxil and mesh.ps.dxil."""
import pathlib
import subprocess

HERE = pathlib.Path(__file__).resolve().parent
DXC = HERE.parent.parent / "build/deps/dxc/bin/dxc"
for source, profile, output, defines in [("mesh.ms.hlsl", "ms_6_5", "mesh.ms.dxil", []),
                                         ("mesh.ms.hlsl", "ms_6_5", "mesh_payload.ms.dxil", ["-D", "PAYLOAD"]),
                                         ("mesh.ms.hlsl", "ms_6_5", "mesh_distances.ms.dxil", ["-D", "DISTANCES"]),
                                         ("mesh.as.hlsl", "as_6_5", "mesh.as.dxil", []),
                                         ("mesh.ps.hlsl", "ps_6_5", "mesh.ps.dxil", [])]:
    subprocess.run([str(DXC), "-T", profile, "-E", "main", *defines, "-Fo", str(HERE / output), str(HERE / source)],
                   check=True, stdout=subprocess.DEVNULL)
