#!/bin/sh
# Compiles tests/d3d11/viewports.hlsl's entry points to the DXBC fixtures tests/d3d11/viewports.c reads,
# with the pinned vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
"$compiler" -x hlsl -b dxbc-tpf -p vs_4_0 -e vs_main -o "$here/viewports.vs_main.dxbc" "$here/viewports.hlsl"
"$compiler" -x hlsl -b dxbc-tpf -p gs_4_0 -e gs_main -o "$here/viewports.gs_main.dxbc" "$here/viewports.hlsl"
"$compiler" -x hlsl -b dxbc-tpf -p ps_4_0 -e ps_main -o "$here/viewports.ps_main.dxbc" "$here/viewports.hlsl"
