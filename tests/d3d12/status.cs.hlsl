// tests/d3d12/tiled.c's DXIL residency program: thread k reads texel (5, 5) of the 256x256 reserved
// texture's tile (k & 1, k >> 1) with Load and with SampleLevel, writing CheckAccessFullyMapped of
// each status (o[k], o[8 + k]) and the Load's status itself (o[4 + k]). Built by status_cs.py.
#define RS "DescriptorTable(SRV(t0), UAV(u0)), StaticSampler(s0, filter = FILTER_MIN_MAG_MIP_POINT)"
Texture2D<float4> t : register(t0);
RWStructuredBuffer<uint> o : register(u0);
SamplerState s : register(s0);
[RootSignature(RS)] [numthreads(4, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint2 p = uint2((id.x & 1) * 128 + 5, (id.x >> 1) * 128 + 5);
    uint status, sampled;
    float4 v = t.Load(int3(p, 0), int2(0, 0), status);
    float4 w = t.SampleLevel(s, (float2(p) + 0.5) / 256.0, 0, int2(0, 0), sampled);
    o[id.x] = CheckAccessFullyMapped(status) ? 1 : 0;
    o[4 + id.x] = status;
    o[8 + id.x] = CheckAccessFullyMapped(sampled) ? 1 : 0;
    o[12 + id.x] = asuint(v.x + w.x) == 0xffffffff ? 1 : 0;   // keeps the texels read
}
