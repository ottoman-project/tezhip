// Feature levels 10_0 and 10_1 (tests/d3d11/levels10.c): a quad from SV_VertexID, a Shader Model 4.1 pixel stage
// gathering a 2 x 2 texture's red channel at its centre, and a Shader Model 4.0 one.
Texture2D<float> t : register(t0);
SamplerState s : register(s0);

float4 vs_main(uint id : SV_VertexID) : SV_Position {
    return float4((id & 1) * 2.0 - 1.0, (id >> 1) * -2.0 + 1.0, 0.0, 1.0);
}

float4 ps_gather(float4 position : SV_Position) : SV_Target {
    return t.Gather(s, float2(0.5, 0.5));
}

float4 ps_plain(float4 position : SV_Position) : SV_Target {
    return float4(1.0, 0.0, 0.0, 1.0);
}
