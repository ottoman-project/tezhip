"""Compiles tests/d3d12/rays.c's library and its root signatures with the pinned DXC (tests/suites/build_dxc.py):
rays.lib.dxil, rays.root.bin (RS), rays.local.bin (LRS), rays.cs.dxil (rays.cs.hlsl) and rays.declared.dxil, the library with its
state object declared in it. rays.inline.dxil also traces inline in the ray generation shader."""
import pathlib
import subprocess

HERE = pathlib.Path(__file__).resolve().parent
DXC = HERE.parent.parent / "build/deps/dxc/bin/dxc"
for arguments, output in [(["-T", "lib_6_3"], "rays.lib.dxil"),
                          (["-T", "lib_6_5", "-D", "INLINE_QUERY"], "rays.inline.dxil"),
                          (["-T", "lib_6_3", "-D", "DECLARED"], "rays.declared.dxil"),
                          (["-T", "rootsig_1_1", "-E", "RS"], "rays.root.bin"),
                          (["-T", "rootsig_1_1", "-E", "LRS"], "rays.local.bin"),
                          (["-T", "cs_6_5", "-E", "main"], "rays.cs.dxil")]:
    subprocess.run([str(DXC), *arguments, "-Fo", str(HERE / output), str(HERE / ("rays.cs.hlsl" if output == "rays.cs.dxil" else "rays.hlsl"))], check=True, stdout=subprocess.DEVNULL)
