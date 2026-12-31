// dxc -T cs_6_6 -E main -Fo typed_atomic.cs.dxil typed_atomic.cs.hlsl
// An SM 6.6 unsigned maximum across both lanes of an RG32_UINT UAV.
[numthreads(1, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    RWTexture2D<uint64_t> target = ResourceDescriptorHeap[0];
    InterlockedMax(target[id.xy], (uint64_t(id.z) << 32) | id.x);
}
