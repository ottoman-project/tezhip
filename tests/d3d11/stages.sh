#!/bin/sh
# Compiles tests/d3d11/stages.hlsl's entry points to the DXBC fixtures tests/d3d11/stages.c reads,
# with the pinned vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
for entry in vs_points vs_plain; do
    "$compiler" -x hlsl -b dxbc-tpf -p vs_4_0 -e $entry -o "$here/stages.$entry.dxbc" "$here/stages.hlsl"
done
for entry in ps_data ps_color ps_constants ps_textures ps_nulls ps_null_samples ps_wide ps_narrow; do
    "$compiler" -x hlsl -b dxbc-tpf -p ps_4_0 -e $entry -o "$here/stages.$entry.dxbc" "$here/stages.hlsl"
done
