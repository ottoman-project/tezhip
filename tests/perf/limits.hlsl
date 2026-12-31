// tests/perf/limits.c's shaders: a quad moved by a constant buffer, coloured by a texture.
cbuffer Constants : register(b0) { float4 moved; };
Texture2D<float4> image : register(t0);
SamplerState point_sampler : register(s0);
struct Varyings { float4 position : SV_Position; float2 uv : TEXCOORD; };
Varyings vs_main(float4 position : POSITION) {
    Varyings o;
    o.position = float4(position.xy + moved.xy, 0.5, 1);
    o.uv = position.xy * 0.5 + 0.5;
    return o;
}
float4 ps_main(Varyings i) : SV_Target { return image.Sample(point_sampler, i.uv) * i.position.w; }
StructuredBuffer<float4> colors : register(t0);
float4 ps_views_main(Varyings i) : SV_Target { return colors[0] * i.position.w; }
