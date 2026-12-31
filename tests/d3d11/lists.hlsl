// tests/d3d11/lists.c's shaders, compiled with vkd3d-compiler 2.1 (tests/d3d11/lists.sh).

cbuffer Tint : register(b0) { float4 tint; };
Texture2D<float4> color : register(t0);
SamplerState point_sampler : register(s0);

struct Varyings { float4 position : SV_Position; };

Varyings vs_main(float3 position : POSITION) {
    Varyings o;
    o.position = float4(position, 1);
    return o;
}

// The texture's one texel, tinted.
float4 ps_main(Varyings i) : SV_Target { return tint * color.Sample(point_sampler, float2(0.5, 0.5)); }

// Seven more constant buffers added to the tinted texel: a set of eight dynamic buffers, more
// offsets than a bind packet holds.
cbuffer C1 : register(b1) { float4 c1; };
cbuffer C2 : register(b2) { float4 c2; };
cbuffer C3 : register(b3) { float4 c3; };
cbuffer C4 : register(b4) { float4 c4; };
cbuffer C5 : register(b5) { float4 c5; };
cbuffer C6 : register(b6) { float4 c6; };
cbuffer C7 : register(b7) { float4 c7; };

float4 ps_many(Varyings i) : SV_Target {
    return tint * color.Sample(point_sampler, float2(0.5, 0.5)) + c1 + c2 + c3 + c4 + c5 + c6 + c7;
}

// Two: the tinted texel plus one more buffer's.
float4 ps_two(Varyings i) : SV_Target { return tint * color.Sample(point_sampler, float2(0.5, 0.5)) + c1; }

// All fourteen constant buffers. The last six carry their offsets in the descriptors.
cbuffer C8 : register(b8) { float4 c8; };
cbuffer C9 : register(b9) { float4 c9; };
cbuffer C10 : register(b10) { float4 c10; };
cbuffer C11 : register(b11) { float4 c11; };
cbuffer C12 : register(b12) { float4 c12; };
cbuffer C13 : register(b13) { float4 c13; };

float4 ps_all(Varyings i) : SV_Target {
    return ps_many(i) + c8 + c9 + c10 + c11 + c12 + c13;
}
