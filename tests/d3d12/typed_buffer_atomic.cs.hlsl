// dxc -T cs_6_6 -E main -Fo typed_buffer_atomic.cs.dxil typed_buffer_atomic.cs.hlsl
// Typed buffers need a texel buffer view, outside the supported texture path.
[numthreads(1, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    RWBuffer<uint64_t> target = ResourceDescriptorHeap[0];
    InterlockedMax(target[id.x], (uint64_t(id.z) << 32) | id.x);
}
