// tests/d3d11/aspects.c's shaders, compiled with vkd3d-compiler 2.1 (tests/d3d11/aspects.sh).

// One clockwise triangle over the viewport.
float4 vs_main(uint id : SV_VertexID) : SV_Position {
    return float4((id & 2) ? 3.0 : -1.0, (id & 1) ? 3.0 : -1.0, 0, 1);
}

// Stencil through an X..._G8_UINT view (in green, as D3D11 reads it), depth through an
// R..._X8_TYPELESS one.
Texture2D<uint4> stencil : register(t0);
Texture2D<float4> depth : register(t1);

float4 ps_main(float4 position : SV_Position) : SV_Target {
    uint4 s = stencil.Load(int3(position.xy, 0));
    return float4(s.g, s.r, depth.Load(int3(position.xy, 0)).r, s.a);
}
