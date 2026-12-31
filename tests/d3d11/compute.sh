#!/bin/sh
# Compiles tests/d3d11/compute.hlsl's entry points to the DXBC fixtures tests/d3d11/compute.c reads,
# with the pinned vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
for entry in cs_write cs_read; do
    "$compiler" -x hlsl -b dxbc-tpf -p cs_5_0 -e $entry -o "$here/compute.$entry.dxbc" "$here/compute.hlsl"
done
