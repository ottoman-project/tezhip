#!/bin/sh
# Compiles tests/d3d11/stencil_ref.hlsl's entry points to the DXBC fixtures tests/d3d11/stencil_ref.c reads,
# with the pinned vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
"$compiler" -x hlsl -b dxbc-tpf -p vs_5_0 -e vs_main -o "$here/stencil_ref.vs_main.dxbc" "$here/stencil_ref.hlsl"
"$compiler" -x hlsl -b dxbc-tpf -p ps_5_0 -e ps_ref -o "$here/stencil_ref.ps_ref.dxbc" "$here/stencil_ref.hlsl"
"$compiler" -x hlsl -b dxbc-tpf -p ps_5_0 -e ps_green -o "$here/stencil_ref.ps_green.dxbc" "$here/stencil_ref.hlsl"
