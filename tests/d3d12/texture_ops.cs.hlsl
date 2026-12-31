// dxc -T cs_6_6 -E main -Fo texture_ops.cs.dxil texture_ops.cs.hlsl
// Exercise the atomic pointer decoration when different lanes choose different textures.
[numthreads(32, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    RWTexture2D<uint64_t> u = ResourceDescriptorHeap[NonUniformResourceIndex(id.x + 2)];
    RWTexture2D<int64_t> s = ResourceDescriptorHeap[1];
    RWByteAddressBuffer results = ResourceDescriptorHeap[0];
    const uint64_t value = (uint64_t(id.z) << 32) | id.y;
    uint64_t old;
    InterlockedAdd(u[id.xy], value, old);
    InterlockedAnd(u[id.xy], old);
    InterlockedOr(u[id.xy], value);
    InterlockedXor(u[id.xy], value);
    InterlockedMin(u[id.xy], value);
    InterlockedMax(u[id.xy], value);
    InterlockedExchange(u[id.xy], value, old);
    InterlockedCompareExchange(u[id.xy], old, value, old);
    InterlockedMin(s[id.xy], int64_t(value));
    InterlockedMax(s[id.xy], int64_t(old));
    results.Store<uint64_t>(id.x * 8, old);
}
