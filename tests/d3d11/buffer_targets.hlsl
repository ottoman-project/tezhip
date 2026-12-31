// Render target views of buffers (tests/d3d11/buffer_targets.c): a full-target triangle, a pixel stage writing a
// constant colour, and one reading a buffer's texel (the one its pixel's x names) through a shader resource view.
cbuffer draw : register(b0) {
    float4 colour;
    uint4 index;
};
Buffer<float4> source : register(t0);

float4 vs_main(uint id : SV_VertexID) : SV_Position {
    float2 p = float2((id << 1) & 2, id & 2);
    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
}

float4 ps_colour() : SV_Target { return colour; }

float4 ps_read(float4 position : SV_Position) : SV_Target { return source.Load(uint(position.x)); }
