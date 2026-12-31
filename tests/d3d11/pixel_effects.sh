#!/bin/sh
# Compiles tests/d3d11/pixel_effects.hlsl's entry points to the DXBC fixtures tests/d3d11/pixel_effects.c reads,
# with the pinned vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
"$compiler" -x hlsl -b dxbc-tpf -p vs_5_0 -e vs_full -o "$here/pixel_effects.vs_full.dxbc" "$here/pixel_effects.hlsl"
"$compiler" -x hlsl -b dxbc-tpf -p ps_5_0 -e ps_count -o "$here/pixel_effects.ps_count.dxbc" "$here/pixel_effects.hlsl"
"$compiler" -x hlsl -b dxbc-tpf -p ps_5_0 -e ps_count_sample -o "$here/pixel_effects.ps_count_sample.dxbc" "$here/pixel_effects.hlsl"
