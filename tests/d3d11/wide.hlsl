// R32G32B32 textures (tests/d3d11/wide.c): a full-target triangle, and pixel stages loading the texel under the pixel
// as floats and as unsigned integers.
Texture2D<float4> floats : register(t0);
Texture2D<uint4> uints : register(t1);

float4 vs_main(uint id : SV_VertexID) : SV_Position {
    float2 p = float2((id << 1) & 2, id & 2);
    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
}

float4 ps_float(float4 position : SV_Position) : SV_Target { return floats.Load(int3(position.xy, 0)); }

uint4 ps_uint(float4 position : SV_Position) : SV_Target { return uints.Load(int3(position.xy, 0)); }
