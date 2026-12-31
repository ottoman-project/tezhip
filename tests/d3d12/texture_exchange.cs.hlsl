// dxc -T cs_6_6 -E main -Fo texture_exchange.cs.dxil texture_exchange.cs.hlsl
RWTexture2D<uint64_t> target : register(u0);
RWByteAddressBuffer previous : register(u1);

[numthreads(1, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint64_t old;
    InterlockedCompareExchange(target[id.xy], (uint64_t(1) << 32) | id.x, uint64_t(17), old);
    previous.Store<uint64_t>(id.x * 8, old);
}
