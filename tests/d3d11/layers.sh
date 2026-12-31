#!/bin/sh
# Compiles tests/d3d11/layers.hlsl's entry points to the DXBC fixtures tests/d3d11/layers.c reads,
# with the pinned vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
for entry in vs_layer vs_viewport vs_patch; do
    "$compiler" -x hlsl -b dxbc-tpf -p vs_5_0 -e $entry -o "$here/layers.$entry.dxbc" "$here/layers.hlsl"
done
"$compiler" -x hlsl -b dxbc-tpf -p hs_5_0 -e hs_main -o "$here/layers.hs_main.dxbc" "$here/layers.hlsl"
"$compiler" -x hlsl -b dxbc-tpf -p ds_5_0 -e ds_layer -o "$here/layers.ds_layer.dxbc" "$here/layers.hlsl"
"$compiler" -x hlsl -b dxbc-tpf -p ps_5_0 -e ps_main -o "$here/layers.ps_main.dxbc" "$here/layers.hlsl"
