Texture2D<float4> tile : register(t0);
SamplerState nearestSampler : register(s0);
cbuffer Material : register(b0) { float4 reserved; float4 tint; };
struct Varying { float4 position : SV_Position; float2 uv : TEXCOORD0; };
float4 ps(Varying v) : SV_Target0 { return tile.Sample(nearestSampler, v.uv) * tint; }
