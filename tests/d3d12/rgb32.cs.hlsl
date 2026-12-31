// dxc -T cs_6_0 -E main -Qstrip_debug -Qstrip_reflect -Fo rgb32.cs.dxil rgb32.cs.hlsl
Buffer<float3> floats : register(t0);
Buffer<uint3> unsignedWords : register(t1);
Buffer<int3> signedWords : register(t2);
RWByteAddressBuffer result : register(u0);

[numthreads(1, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint i = id.x;
    result.Store3(12 * i, asuint(floats[i]));
    result.Store3(12 * (8 + i), unsignedWords[i]);
    result.Store3(12 * (16 + i), asuint(signedWords[i]));
}
