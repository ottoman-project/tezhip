struct Varying { float4 position : SV_Position; float2 uv : TEXCOORD0; };
Varying vs(float2 p : POSITION) {
    Varying v;
    v.position = float4(p.x, -p.y, 0, 1);
    v.uv = p * 0.5 + 0.5;
    return v;
}
Texture2D<float4> tile : register(t0);
SamplerState nearestSampler : register(s0);
float4 ps(Varying v) : SV_Target0 { return tile.Sample(nearestSampler, v.uv); }
