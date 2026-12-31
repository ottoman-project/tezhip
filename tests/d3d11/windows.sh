#!/bin/sh
# Compiles tests/d3d11/windows.hlsl for both windows.c tests: DXBC with the pinned vkd3d-compiler (tests/suites/build_vkd3d.py),
# DXIL with the pinned DXC (tests/suites/build_dxc.py).
set -e
here=$(dirname "$0")
"${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}" -x hlsl -b dxbc-tpf -p cs_5_0 -e main -o "$here/windows.dxbc" "$here/windows.hlsl"
"${DXC:-$here/../../build/deps/dxc/bin/dxc}" -T cs_6_2 -E main -Fo "$here/windows.dxil" "$here/windows.hlsl"
