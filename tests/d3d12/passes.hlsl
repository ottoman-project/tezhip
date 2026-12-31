// tests/d3d12/passes.c's shaders, compiled with vkd3d-compiler 2.1 (tests/d3d12/passes.sh).
cbuffer Draw : register(b0) { float4 color; float depth; };
RWStructuredBuffer<uint> words : register(u2);

// The whole viewport, as a triangle at `depth`.
float4 vs_main(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3 : -1, id == 2 ? 3 : -1, depth, 1); }

struct Colors { float4 first : SV_Target0; float4 second : SV_Target1; };
Colors ps_flat(float4 at : SV_Position) { Colors o; o.first = color; o.second = color.bgra; return o; }
// Each pixel's word, and the word of the pixel opposite, which another part of the target wrote.
Colors ps_write(float4 at : SV_Position) {
    uint x = at.x, y = at.y;
    words[128 * y + x] = 128 * y + x + 1;
    Colors o; o.first = o.second = color; return o;
}
Colors ps_read(float4 at : SV_Position) {
    uint x = at.x, y = at.y;
    Colors o; o.first = o.second = words[128 * (127 - y) + 127 - x] == 16384 - (128 * y + x) ? float4(0, 1, 0, 1) : float4(1, 0, 0, 1);
    return o;
}
