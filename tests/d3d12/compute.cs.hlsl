// A dispatch reading root constants (b0), a structured buffer (t0) and a static sampler's view of a
// texture (t1, s0), and writing a raw buffer (u0) and a typed one (u1).
cbuffer constants : register(b0)
{
    uint scale;
    uint bias;
};

StructuredBuffer<uint> input : register(t0);
Texture2D<float4> image : register(t1);
SamplerState point_clamp : register(s0);
RWByteAddressBuffer words : register(u0);
RWBuffer<float4> texels : register(u1);

[numthreads(16, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint i = id.x;
    words.Store(4 * i, input[i] * scale + bias);
    // Texel i of a 4 x 4 texture through the static sampler, at its center.
    float2 at = (float2(i % 4, i / 4) + 0.5) / 4.0;
    texels[i] = image.SampleLevel(point_clamp, at, 0) + float4(0, 0, 0, i);
}
