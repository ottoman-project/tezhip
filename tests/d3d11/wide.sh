#!/bin/sh
# Compiles tests/d3d11/wide.hlsl's entry points to the DXBC fixtures tests/d3d11/wide.c reads,
# with the pinned vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
"$compiler" -x hlsl -b dxbc-tpf -p vs_4_0 -e vs_main -o "$here/wide.vs_main.dxbc" "$here/wide.hlsl"
for entry in ps_float ps_uint; do
    "$compiler" -x hlsl -b dxbc-tpf -p ps_4_0 -e $entry -o "$here/wide.$entry.dxbc" "$here/wide.hlsl"
done
