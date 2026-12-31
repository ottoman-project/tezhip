// tests/d3d11/pixel_effects.c's shaders (tests/d3d11/pixel_effects.sh): a full-target quad (a strip of four vertices,
// within the viewport: Metal splits a triangle it clips, whose inner edges' pixels are then shaded once a piece), and
// pixel shaders counting their invocations into u1, once a pixel and once a sample (SV_SampleIndex).
float4 vs_full(uint id : SV_VertexID) : SV_Position {
    return float4((id & 2) ? 1.0 : -1.0, (id & 1) ? 1.0 : -1.0, 0, 1);
}

RWBuffer<uint> u : register(u1);

float4 ps_count(float4 p : SV_Position) : SV_Target {
    InterlockedAdd(u[0], 1);
    return float4(0, 1, 0, 1);
}

float4 ps_count_sample(uint s : SV_SampleIndex) : SV_Target {
    InterlockedAdd(u[0], 1);
    return float4(0, 1, 0, s);
}
