// D3D11 stages for rumi.d3d_layout_stage's test (tests/shader/d3d_layout.py): several constant
// buffers at sparse registers, a texture, an array, a structured buffer, a comparison read and two
// samplers in the pixel stage; two constant buffers and the vertex and instance IDs in the vertex
// stage; a constant buffer, a texture, a structured UAV and a typed UAV in the compute stage.
// Compiled by the pinned vkd3d 2.1 (tests/suites/build_vkd3d.py):
//   vkd3d-compiler -x hlsl -p ps_5_0 -e ps tests/shader/d3d_layout.hlsl -o tests/shader/d3d_layout.ps.dxbc
// and likewise vs_5_0 -e vs and cs_5_0 -e cs.
cbuffer A : register(b2) { float4 a; };
cbuffer B : register(b5) { float4 b; };
cbuffer C : register(b12) { float4 c[4]; };
Texture2D t3 : register(t3);
Texture2DArray t7 : register(t7);
StructuredBuffer<float4> sb : register(t9);
SamplerState s1 : register(s1);
SamplerComparisonState s4 : register(s4);
Texture2D<float> shadow : register(t10);
float4 ps(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0 {
    return a + b + c[uint(uv.x) & 3] + t3.Sample(s1, uv) + t7.Sample(s1, float3(uv, 1)) + sb[uint(pos.x)]
        + shadow.SampleCmpLevelZero(s4, uv, 0.5);
}
struct VOut { float4 pos : SV_Position; float id : ID; };
VOut vs(float4 p : POSITION, uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    VOut o; o.pos = p + a + c[vid & 3]; o.id = float(vid + iid); return o;
}
RWStructuredBuffer<uint> counts : register(u1);
RWTexture2D<float4> image : register(u3);
[numthreads(8, 4, 1)]
void cs(uint3 id : SV_DispatchThreadID) {
    InterlockedAdd(counts[0], 1);
    image[id.xy] = a + t3.Load(int3(id.xy, 0));
}
