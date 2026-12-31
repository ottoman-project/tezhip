// Shared resources (tests/d3d11/sharing.c): a full-target triangle, and a pixel stage that spins before
// writing its colour, so the GPU work a device submits outlasts another device's submission after it.
cbuffer draw : register(b0) {
    float4 colour;
    uint spins;
};

float4 vs_main(uint id : SV_VertexID) : SV_Position {
    float2 p = float2((id << 1) & 2, id & 2);
    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
}

float4 ps_slow(float4 position : SV_Position) : SV_Target {
    float x = position.x * 0.001;
    for (uint i = 0; i < spins; ++i) x = frac(x * 1.0001 + 0.3);
    if (x < 0) discard;
    return colour;
}
