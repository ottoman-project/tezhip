#!/bin/sh
# Compiles tests/d3d11/bias.hlsl's entry points to the DXBC fixtures tests/d3d11/bias.c reads,
# with the pinned vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
"$compiler" -x hlsl -b dxbc-tpf -p vs_4_0 -e vs_main -o "$here/bias.vs_main.dxbc" "$here/bias.hlsl"
for entry in ps_sample ps_bias ps_level ps_grad ps_two; do
    "$compiler" -x hlsl -b dxbc-tpf -p ps_4_0 -e $entry -o "$here/bias.$entry.dxbc" "$here/bias.hlsl"
done
