#!/bin/sh
# Compiles tests/d3d11/uav_stages.hlsl's entry points to the DXBC fixtures tests/d3d11/uav_stages.c reads,
# with the pinned vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
"$compiler" -x hlsl -b dxbc-tpf -p vs_5_0 -e vs_main -o "$here/uav_stages.vs_main.dxbc" "$here/uav_stages.hlsl"
"$compiler" -x hlsl -b dxbc-tpf -p gs_5_0 -e gs_main -o "$here/uav_stages.gs_main.dxbc" "$here/uav_stages.hlsl"
"$compiler" -x hlsl -b dxbc-tpf -p ps_5_0 -e ps_main -o "$here/uav_stages.ps_main.dxbc" "$here/uav_stages.hlsl"
"$compiler" -x hlsl -b dxbc-tpf -p cs_5_0 -e cs_main -o "$here/uav_stages.cs_main.dxbc" "$here/uav_stages.hlsl"
