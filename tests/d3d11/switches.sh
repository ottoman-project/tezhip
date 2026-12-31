#!/bin/sh
# Compiles tests/d3d11/switches.hlsl to the DXBC fixtures tests/d3d11/switches.c reads, with the pinned vkd3d-compiler
# (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
for entry in vs_plain vs_moved vs_twice vs_fetch ps_texture ps_constant ps_tinted ps_twice ps_pair ps_many; do
    "$compiler" -x hlsl -b dxbc-tpf -p "${entry%%_*}_5_0" -e $entry -o "$here/switches.$entry.dxbc" "$here/switches.hlsl"
done
