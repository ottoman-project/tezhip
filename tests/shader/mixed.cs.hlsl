// dxc -T cs_6_6 -E main -Fo mixed.cs.dxil mixed.cs.hlsl
// One heap UAV needs a typed atomic. The other is only written.
[numthreads(8, 1, 1)]
void main(uint id : SV_DispatchThreadID)
{
    RWTexture2D<uint> counts = ResourceDescriptorHeap[0];
    RWTexture2D<uint> dst = ResourceDescriptorHeap[1];
    uint old;
    InterlockedMax(counts[uint2(id, 0)], id + 1, old);
    dst[uint2(id, 0)] = old;
}
