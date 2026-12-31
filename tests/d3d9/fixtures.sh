#!/bin/sh
# Tezhip's Direct3D 9 shader fixtures: Shader Model 2 bytecode from the HLSL beside them, compiled with the pinned
# vkd3d-compiler (tests/suites/build_vkd3d.py; VKD3D_COMPILER overrides it).
set -e
cd "$(dirname "$0")/../.."
compiler=${VKD3D_COMPILER:-build/third_party/vkd3d-install/bin/vkd3d-compiler}
compile() { "$compiler" -x hlsl -b d3dbc -p "$1" -e "$2" -o "$3" "$4"; }
compile vs_2_0 vs_main tests/d3d9/tile.vs_main.d3dbc tests/d3d9/tile.hlsl
compile ps_2_0 ps_main tests/d3d9/tile.ps_main.d3dbc tests/d3d9/tile.hlsl
compile ps_2_0 ps_tint tests/d3d9/tile.ps_tint.d3dbc tests/d3d9/tile.hlsl
compile vs_2_0 vs_main tests/d3d9/draws.vs_main.d3dbc tests/d3d9/draws.hlsl
compile ps_2_0 ps_main tests/d3d9/draws.ps_main.d3dbc tests/d3d9/draws.hlsl
compile ps_2_0 ps_two tests/d3d9/draws.ps_two.d3dbc tests/d3d9/draws.hlsl
compile vs_3_0 vs_fetch tests/d3d9/draws.vs_fetch.d3dbc tests/d3d9/draws.hlsl
compile vs_2_0 vs_main tests/shader/d3d9_ops.vs.d3dbc tests/shader/d3d9_ops.hlsl
compile ps_2_0 ps_main tests/shader/d3d9_ops.ps.d3dbc tests/shader/d3d9_ops.hlsl
