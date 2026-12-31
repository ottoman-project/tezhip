// RESOURCE_CLAMP textures' minimum LOD (tests/d3d11/clamp.c): a full-target triangle over an 8 x 8 target; pixel stages
// sampling a 4-level 8 x 8 texture implicitly (LOD 0 there), at a level from the constant buffer, and with one texel's
// gradients; a vertex stage reading level 0 at its middle for a pixel stage to write.
Texture2D<float4> t : register(t0);
Texture2D<float4> plain : register(t1);
SamplerState s : register(s0);
cbuffer draw : register(b0) { float level; float pad[3]; };

struct vout { float4 p : SV_Position; float4 c : COLOR; };

float4 position(uint id) {
    float2 p = float2((id << 1) & 2, id & 2);
    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
}

float4 vs_main(uint id : SV_VertexID) : SV_Position { return position(id); }

vout vs_read(uint id : SV_VertexID) {
    vout o;
    o.p = position(id);
    o.c = t.SampleLevel(s, float2(0.5, 0.5), 0);
    return o;
}

float4 ps_sample(float4 p : SV_Position) : SV_Target { return t.Sample(s, p.xy / 8.0); }
float4 ps_level(float4 p : SV_Position) : SV_Target { return t.SampleLevel(s, p.xy / 8.0, level); }
float4 ps_grad(float4 p : SV_Position) : SV_Target { return t.SampleGrad(s, p.xy / 8.0, float2(0.125, 0), float2(0, 0.125)); }
float4 ps_plain(float4 p : SV_Position) : SV_Target { return plain.Sample(s, p.xy / 8.0); }
float4 ps_color(vout i) : SV_Target { return i.c; }
