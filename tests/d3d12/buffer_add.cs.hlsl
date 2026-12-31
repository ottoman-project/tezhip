// dxc -T cs_6_6 -E main -Fo buffer_add.cs.dxil buffer_add.cs.hlsl
// Compatibility test only. The first descriptor still holds a typed R32_UINT UAV.
[numthreads(16, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    RWByteAddressBuffer target = ResourceDescriptorHeap[0];
    uint previous, bytes;
    target.GetDimensions(bytes);
    target.InterlockedAdd(4 * id.x, 1, previous);
    target.Store(4 * (32 + id.x), bytes + previous);
}
