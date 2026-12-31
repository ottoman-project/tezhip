// Sampling a texture's other subresources, or its depth, while it is a render target (tests/d3d11/feedback.c).
Texture2D<float> source : register(t0);
float4 vs_main(uint id : SV_VertexID) : SV_Position {
    float2 p = float2((id << 1) & 2, id & 2);
    return float4(p * float2(2, -2) + float2(-1, 1), 0.5, 1);
}
float4 ps_half(float4 p : SV_Position) : SV_Target { return source.Load(int3(int2(p.xy) * 2, 0)) * 0.5; }
float4 ps_depth(float4 p : SV_Position) : SV_Target { return source.Load(int3(int2(p.xy), 0)); }
