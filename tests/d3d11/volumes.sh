#!/bin/sh
# Compiles tests/d3d11/volumes.hlsl to the DXBC fixture tests/d3d11/volumes.c reads, with the
# pinned vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
"$compiler" -x hlsl -b dxbc-tpf -p cs_5_0 -e cs_main -o "$here/volumes.cs_main.dxbc" "$here/volumes.hlsl"
