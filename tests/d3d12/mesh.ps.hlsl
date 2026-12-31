// tests/d3d12/mesh.c's pixel stage: VAL and PRIM (which DXC packs in one register, a vertex and a
// primitive output) as red and green. Built by tests/d3d12/mesh_dxil.py.
float4 main(float4 pos : SV_Position, nointerpolation uint v : VAL, nointerpolation uint p : PRIM) : SV_Target
{
    return float4(v, p, 0, 255) / 255.0;
}
