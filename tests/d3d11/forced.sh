#!/bin/sh
# Compiles tests/d3d11/forced.hlsl's entry points to the DXBC fixtures tests/d3d11/forced.c reads, with the pinned
# vkd3d-compiler (tests/suites/build_vkd3d.py), and writes the token-written ones (forced_tokens.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
"$compiler" -x hlsl -b dxbc-tpf -p vs_5_0 -e vs_main -o "$here/forced.vs_main.dxbc" "$here/forced.hlsl"
"$compiler" -x hlsl -b dxbc-tpf -p ps_5_0 -e ps_attr -o "$here/forced.ps_attr.dxbc" "$here/forced.hlsl"
python3 "$here/forced_tokens.py"
