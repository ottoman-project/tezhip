// dxc -T cs_6_6 -E main -Fo direct.cs.dxil direct.cs.hlsl
// Distinct heap handles. Only the second texture's residency is observed.
RWByteAddressBuffer dst : register(u0);
[numthreads(8, 1, 1)]
void main(uint id : SV_DispatchThreadID)
{
    Texture2D<uint> a = ResourceDescriptorHeap[NonUniformResourceIndex(id)];
    Texture2D<uint> b = ResourceDescriptorHeap[NonUniformResourceIndex(id + 8)];
    uint status;
    uint x = a.Load(int3(id, 0, 0));
    uint y = b.Load(int3(id, 1, 0), int2(0, 0), status);
    dst.Store(id * 4, x + (CheckAccessFullyMapped(status) ? y : 0));
}
