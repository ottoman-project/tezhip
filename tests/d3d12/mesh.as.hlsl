// tests/d3d12/mesh.c's amplification stage: thread group a launches two mesh thread groups whose
// payload's base is k.z + a. Built by tests/d3d12/mesh_dxil.py.
#define RS "RootConstants(num32BitConstants=4, b0)"
struct Payload { uint base; };
cbuffer K : register(b0) { uint4 k; };
groupshared Payload pl;
[RootSignature(RS)] [numthreads(1, 1, 1)]
void main(uint a : SV_GroupID)
{
    pl.base = k.z + a;
    DispatchMesh(2, 1, 1, pl);
}
