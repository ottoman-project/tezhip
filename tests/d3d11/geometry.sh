#!/bin/sh
# Compiles tests/d3d11/geometry.hlsl's entry points to the DXBC fixtures tests/d3d11/geometry.c reads,
# with the pinned vkd3d-compiler (tests/suites/build_vkd3d.py).
set -e
here=$(dirname "$0")
compiler=${VKD3D_COMPILER:-$here/../../build/third_party/vkd3d-install/bin/vkd3d-compiler}
for entry in vs_main vs_layer; do
    "$compiler" -x hlsl -b dxbc-tpf -p vs_5_0 -e $entry -o "$here/geometry.$entry.dxbc" "$here/geometry.hlsl"
done
for entry in gs_pass gs_twice gs_viewports; do
    "$compiler" -x hlsl -b dxbc-tpf -p gs_5_0 -e $entry -o "$here/geometry.$entry.dxbc" "$here/geometry.hlsl"
done
for entry in hs_main hs_quad hs_quad_ones; do
    "$compiler" -x hlsl -b dxbc-tpf -p hs_5_0 -e $entry -o "$here/geometry.$entry.dxbc" "$here/geometry.hlsl"
done
for entry in ds_main ds_quad; do
    "$compiler" -x hlsl -b dxbc-tpf -p ds_5_0 -e $entry -o "$here/geometry.$entry.dxbc" "$here/geometry.hlsl"
done
for entry in ps_main ps_plain ps_viewport; do
    "$compiler" -x hlsl -b dxbc-tpf -p ps_5_0 -e $entry -o "$here/geometry.$entry.dxbc" "$here/geometry.hlsl"
done
# As fxc writes them: SV_Position in control points (a hull shader's outputs, a domain shader's inputs) of no
# system value, and a hull shader returning its input control points without a control-point phase.
python3 "$here/fxc_position.py" "$here/geometry.hs_quad_ones.dxbc" "$here/geometry.hs_quad_fxc.dxbc" OSGN pass-through
python3 "$here/fxc_position.py" "$here/geometry.ds_quad.dxbc" "$here/geometry.ds_quad_fxc.dxbc" ISGN
