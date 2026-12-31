#!/bin/sh
# Compiles tests/d3d11/msaa8.hlsl's entry points to the DXBC fixtures tests/d3d11/msaa8.c reads,
# with the pinned vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
"$compiler" -x hlsl -b dxbc-tpf -p vs_4_0 -e vs_edge -o "$here/msaa8.vs_edge.dxbc" "$here/msaa8.hlsl"
"$compiler" -x hlsl -b dxbc-tpf -p ps_4_0 -e ps_white -o "$here/msaa8.ps_white.dxbc" "$here/msaa8.hlsl"
"$compiler" -x hlsl -b dxbc-tpf -p vs_4_0 -e vs_full -o "$here/msaa8.vs_full.dxbc" "$here/msaa8.hlsl"
"$compiler" -x hlsl -b dxbc-tpf -p ps_4_1 -e ps_sample -o "$here/msaa8.ps_sample.dxbc" "$here/msaa8.hlsl"
python3 "$here/msaa8_tokens.py"
"$compiler" -x hlsl -b dxbc-tpf -p ps_5_0 -e ps_omask -o "$here/msaa8.ps_omask.dxbc" "$here/msaa8.hlsl"
"$compiler" -x hlsl -b dxbc-tpf -p ps_4_1 -e ps_read -o "$here/msaa8.ps_read.dxbc" "$here/msaa8.hlsl"
