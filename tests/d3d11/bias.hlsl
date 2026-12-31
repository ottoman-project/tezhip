// Samplers' LOD bias (tests/d3d11/bias.c): an 8 x 8 texture of four levels, each level's red its
// level times 64, sampled over an 8 x 8 target, so implicit and gradient samples sit at LOD 0.
Texture2D<float4> t : register(t0);
SamplerState s0 : register(s0);
SamplerState s1 : register(s1);

float4 vs_main(uint id : SV_VertexID) : SV_Position {
    float2 p = float2((id << 1) & 2, id & 2);
    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
}

float4 ps_sample(float4 position : SV_Position) : SV_Target { return t.Sample(s0, position.xy / 8); }
float4 ps_bias(float4 position : SV_Position) : SV_Target { return t.SampleBias(s0, position.xy / 8, 1.0); }
float4 ps_level(float4 position : SV_Position) : SV_Target { return t.SampleLevel(s0, position.xy / 8, 1.0); }
float4 ps_grad(float4 position : SV_Position) : SV_Target {
    return t.SampleGrad(s0, position.xy / 8, float2(1.0 / 8, 0), float2(0, 1.0 / 8));
}
// Both samplers: s0's level in red, s1's in green.
float4 ps_two(float4 position : SV_Position) : SV_Target {
    return float4(t.Sample(s0, position.xy / 8).r, t.Sample(s1, position.xy / 8).r, 0, 1);
}
