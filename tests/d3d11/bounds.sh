#!/bin/sh
# Compiles tests/d3d11/bounds.hlsl's entry points to the DXBC fixtures tests/d3d11/bounds.c reads,
# with the pinned vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
"$compiler" -x hlsl -b dxbc-tpf -p vs_5_0 -e vs_points -o "$here/bounds.vs_points.dxbc" "$here/bounds.hlsl"
for entry in ps_colour ps_reads; do
    "$compiler" -x hlsl -b dxbc-tpf -p ps_5_0 -e $entry -o "$here/bounds.$entry.dxbc" "$here/bounds.hlsl"
done
"$compiler" -x hlsl -b dxbc-tpf -p cs_5_0 -e cs_store -o "$here/bounds.cs_store.dxbc" "$here/bounds.hlsl"
