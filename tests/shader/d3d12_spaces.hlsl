Texture2D<float4> tex : register(t2, space1);
SamplerState s : register(s0, space1);
cbuffer cb : register(b3, space4) { float4 v; uint pick; };
RWStructuredBuffer<uint> out_buf : register(u1, space3);
float4 main(float4 pos : SV_Position, uint id : ID) : SV_Target
{
    out_buf[id] = pick;
    return tex.Sample(s, pos.xy) + v;
}
