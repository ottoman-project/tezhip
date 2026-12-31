#!/bin/sh
# Compiles tests/d3d11/sample_mask.hlsl's entry points to the DXBC fixtures tests/d3d11/sample_mask.c reads,
# with the pinned vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
"$compiler" -x hlsl -b dxbc-tpf -p vs_5_0 -e vs_main -o "$here/sample_mask.vs_main.dxbc" "$here/sample_mask.hlsl"
for entry in ps_one ps_coverage; do
    "$compiler" -x hlsl -b dxbc-tpf -p ps_5_0 -e $entry -o "$here/sample_mask.$entry.dxbc" "$here/sample_mask.hlsl"
done
