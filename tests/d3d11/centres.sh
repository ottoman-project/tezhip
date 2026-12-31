#!/bin/sh
# Compiles tests/d3d11/centres.hlsl's entry points to the DXBC fixtures tests/d3d11/centres.c reads,
# with the pinned vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
"$compiler" -x hlsl -b dxbc-tpf -p vs_5_0 -e vs_main -o "$here/centres.vs_main.dxbc" "$here/centres.hlsl"
for entry in ps_centre ps_centroid; do
    "$compiler" -x hlsl -b dxbc-tpf -p ps_5_0 -e $entry -o "$here/centres.$entry.dxbc" "$here/centres.hlsl"
done
python3 "$here/sample_position.py" "$here/centres.ps_centre.dxbc" "$here/centres.ps_sample.dxbc"
