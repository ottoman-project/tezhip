#!/bin/sh
# Compiles tests/d3d11/lists.hlsl's entry points to the DXBC fixtures tests/d3d11/lists.c reads,
# with the pinned vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
"$compiler" -x hlsl -b dxbc-tpf -p vs_4_0 -e vs_main -o "$here/lists.vs_main.dxbc" "$here/lists.hlsl"
for entry in ps_main ps_many ps_two ps_all; do
    "$compiler" -x hlsl -b dxbc-tpf -p ps_4_0 -e $entry -o "$here/lists.$entry.dxbc" "$here/lists.hlsl"
done
