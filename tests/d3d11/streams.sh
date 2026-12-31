#!/bin/sh
# Compiles tests/d3d11/streams.hlsl's entry points to the DXBC fixtures tests/d3d11/streams.c reads, with the pinned
# vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
for entry in vs_main:vs_5_0 gs_main:gs_5_0 ps_near:ps_5_0 ps_far:ps_5_0; do
    "$compiler" -x hlsl -b dxbc-tpf -p "${entry##*:}" -e "${entry%%:*}" -o "$here/streams.${entry%%:*}.dxbc" "$here/streams.hlsl"
done
