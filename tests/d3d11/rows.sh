#!/bin/sh
# Compiles tests/d3d11/rows.hlsl's entry points to the DXBC fixtures tests/d3d11/rows.c reads, with the pinned
# vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
for entry in vs_main hs_main ds_main gs_main ps_main; do
    "$compiler" -x hlsl -b dxbc-tpf -p "${entry%%_*}_5_0" -e $entry -o "$here/rows.$entry.dxbc" "$here/rows.hlsl"
done
