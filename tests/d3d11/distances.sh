#!/bin/sh
# Compiles tests/d3d11/distances.hlsl's entry points to the DXBC fixtures tests/d3d11/distances.c reads,
# with the pinned vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
"$compiler" -x hlsl -b dxbc-tpf -p vs_5_0 -e vs_main -o "$here/distances.vs_main.dxbc" "$here/distances.hlsl"
for entry in gs_pass gs_swap; do
    "$compiler" -x hlsl -b dxbc-tpf -p gs_5_0 -e $entry -o "$here/distances.$entry.dxbc" "$here/distances.hlsl"
done
"$compiler" -x hlsl -b dxbc-tpf -p ps_5_0 -e ps_read -o "$here/distances.ps_read.dxbc" "$here/distances.hlsl"
