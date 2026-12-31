#!/bin/sh
# Compiles the Shader Model 4 DXBC fixtures of tests/d3d10 with the pinned vkd3d-compiler (tests/suites/build_vkd3d.py).
# Direct3D 10's devices take Shader Model 4 alone, so the D3D10 tests and scene client draw with
# vs_4_0 and ps_4_0 forms of tests/d3d11/geometry.hlsl's and tests/scene's programs; reflect.hlsl is what
# tests/d3d10/functions.c reflects, and effects.fx the effect tests/d3d10/effects.c reads.
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
compile() { "$compiler" -x hlsl -b dxbc-tpf -p "$1" -e "$2" -o "$here/$3" "$4"; }
compile vs_4_0 vs_main geometry.vs_main.dxbc "$here/../d3d11/geometry.hlsl"
compile ps_4_0 ps_plain geometry.ps_plain.dxbc "$here/../d3d11/geometry.hlsl"
compile vs_4_0 vs tile.vert.dxbc "$here/../scene/tile.hlsl"
compile ps_4_0 ps tile.frag.dxbc "$here/../scene/tile.hlsl"
compile ps_4_0 ps tint.frag.dxbc "$here/../scene/tint.hlsl"
compile vs_4_0 vs_main reflect.vs_main.dxbc "$here/reflect.hlsl"
# Level 9 programs (vs_4_0_level_9_1 and ps_4_0_level_9_1), with the Aon9 chunk fxc writes (aon9.py).
compile vs_4_0_level_9_1 vs tile_l9.vert.dxbc "$here/../scene/tile.hlsl"
compile ps_4_0_level_9_1 ps tile_l9.frag.dxbc "$here/../scene/tile.hlsl"
for name in tile_l9.vert tile_l9.frag; do python3 "$here/aon9.py" "$here/$name.dxbc" "$here/$name.dxbc"; done
# The effect, given an expression as fxc writes them (fx_expression.py; vkd3d writes none) and wrapped in a DXBC container
# as the compiler hands effects to applications (fx10.py).
"$compiler" -x hlsl -b fx -p fx_4_0 -o "$here/effects.fx.raw" "$here/effects.fx"
python3 "$here/fx_expression.py" "$here/effects.fx.raw" "$here/effects.fx.raw"
python3 "$here/fx10.py" "$here/effects.fx.raw" "$here/effects.fx.dxbc"
rm "$here/effects.fx.raw"
# The d3d10fx scene's effect (tests/d3d10/scene.c with TEZHIP_SCENE_EFFECT).
"$compiler" -x hlsl -b fx -p fx_4_0 -o "$here/scene.fx.raw" "$here/scene.fx"
python3 "$here/fx10.py" "$here/scene.fx.raw" "$here/scene.fx.dxbc"
rm "$here/scene.fx.raw"
