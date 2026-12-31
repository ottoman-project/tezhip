#!/bin/sh
# Compiles tests/d3d11/tess_clip.hlsl's entry points to the DXBC fixtures tests/d3d11/tess_clip.c reads,
# with the pinned vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
for stage in vs hs ds gs ps; do
    "$compiler" -x hlsl -b dxbc-tpf -p ${stage}_5_0 -e ${stage}_main -o "$here/tess_clip.${stage}_main.dxbc" "$here/tess_clip.hlsl"
done
