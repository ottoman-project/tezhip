#!/bin/sh
# Compiles tests/d3d11/clamp.hlsl's entry points to the DXBC fixtures tests/d3d11/clamp.c reads,
# with the pinned vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
for entry in vs_main vs_read; do
    "$compiler" -x hlsl -b dxbc-tpf -p vs_4_0 -e $entry -o "$here/clamp.$entry.dxbc" "$here/clamp.hlsl"
done
for entry in ps_sample ps_level ps_grad ps_plain ps_color; do
    "$compiler" -x hlsl -b dxbc-tpf -p ps_4_0 -e $entry -o "$here/clamp.$entry.dxbc" "$here/clamp.hlsl"
done
