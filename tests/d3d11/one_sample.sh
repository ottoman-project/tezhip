#!/bin/sh
# Compiles tests/d3d11/one_sample.hlsl to the DXBC fixture both one_sample.c tests read, with the pinned vkd3d-compiler
# (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
"$compiler" -x hlsl -b dxbc-tpf -p cs_5_0 -e main -o "$here/one_sample.dxbc" "$here/one_sample.hlsl"
