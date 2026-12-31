// tests/d3d11/buffers.c's shaders, compiled with vkd3d-compiler 2.1 (tests/d3d11/buffers.sh).

struct Item { float a; uint b; };
Buffer<float4> typed : register(t0);
ByteAddressBuffer words : register(t1);
StructuredBuffer<Item> items : register(t2);

// One clockwise triangle over the viewport.
float4 vs_main(uint id : SV_VertexID) : SV_Position {
    return float4((id & 2) ? 3.0 : -1.0, (id & 1) ? 3.0 : -1.0, 0, 1);
}

float4 ps_main() : SV_Target {
    return float4(typed[1].y, asfloat(words.Load(8)), items[2].a, (float)items[2].b);
}
