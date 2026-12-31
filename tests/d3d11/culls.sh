#!/bin/sh
# Compiles tests/d3d11/culls.hlsl's entry points to the DXBC fixtures tests/d3d11/culls.c reads,
# with the pinned vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
"$compiler" -x hlsl -b dxbc-tpf -p vs_4_0 -e vs_main -o "$here/culls.vs_main.dxbc" "$here/culls.hlsl"
"$compiler" -x hlsl -b dxbc-tpf -p vs_4_0 -e vs_pass -o "$here/culls.vs_pass.dxbc" "$here/culls.hlsl"
"$compiler" -x hlsl -b dxbc-tpf -p gs_4_0 -e gs_main -o "$here/culls.gs_main.dxbc" "$here/culls.hlsl"
"$compiler" -x hlsl -b dxbc-tpf -p ps_4_0 -e ps_main -o "$here/culls.ps_main.dxbc" "$here/culls.hlsl"
