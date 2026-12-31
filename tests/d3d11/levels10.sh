#!/bin/sh
# Compiles tests/d3d11/levels10.hlsl's entry points to the DXBC fixtures tests/d3d11/levels10.c reads, with the pinned
# vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
"$compiler" -x hlsl -b dxbc-tpf -p vs_4_0 -e vs_main -o "$here/levels10.vs_main.dxbc" "$here/levels10.hlsl"
"$compiler" -x hlsl -b dxbc-tpf -p ps_4_1 -e ps_gather -o "$here/levels10.ps_gather.dxbc" "$here/levels10.hlsl"
"$compiler" -x hlsl -b dxbc-tpf -p ps_4_0 -e ps_plain -o "$here/levels10.ps_plain.dxbc" "$here/levels10.hlsl"
