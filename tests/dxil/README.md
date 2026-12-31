# Shader Model 6 reader fixtures

The HLSL and DXC bytecode are from vkd3d-proton revision 71cae091b06571e51446cf2a937f0b04c237c04d.

- ps_color SHA-256 `98d5627a61ae098663baf9164d1678a16c7d09e50160f94e6624f1c25db82682`. [Compiled array](https://raw.githubusercontent.com/HansKristian-Work/vkd3d-proton/71cae091b06571e51446cf2a937f0b04c237c04d/tests/shaders/mesh_shader/headers/ps_color.h) · [HLSL](https://raw.githubusercontent.com/HansKristian-Work/vkd3d-proton/71cae091b06571e51446cf2a937f0b04c237c04d/tests/shaders/mesh_shader/ps_color.ps_6_0.hlsl)

- vs_topology SHA-256 `203ba8c665fb6923ab7b9388696225a78d0320635b3f8cda794db1722d5e3237`. [Compiled array](https://raw.githubusercontent.com/HansKristian-Work/vkd3d-proton/71cae091b06571e51446cf2a937f0b04c237c04d/tests/shaders/pso/headers/vs_topology.h) · [HLSL](https://raw.githubusercontent.com/HansKristian-Work/vkd3d-proton/71cae091b06571e51446cf2a937f0b04c237c04d/tests/shaders/pso/vs_topology.vs_5_0.vs_6_0.hlsl)

- cs_flow: Tezhip's own (`cs_flow.hlsl`), compiled by the DXC `tests/suites/build_dxc.py` builds (v1.9.2609): `dxc -T cs_6_0 -E main -Qstrip_reflect -Qstrip_debug cs_flow.hlsl -Fo cs_flow.dxil`. Its DXIL has loops, a continue, a switch, phis and an early return.
