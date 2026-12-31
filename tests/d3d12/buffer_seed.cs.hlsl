// dxc -T cs_6_6 -E main -Fo buffer_seed.cs.dxil buffer_seed.cs.hlsl
// Adjacent lanes alternate between an R32_UINT and an R16_UINT range.
[numthreads(32, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    RWBuffer<uint> target = ResourceDescriptorHeap[NonUniformResourceIndex(id.x & 1)];
    uint count;
    target.GetDimensions(count);
    target[id.x >> 1] = 100 + id.x;
    target[16 + (id.x >> 1)] = count;
}
