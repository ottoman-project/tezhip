// tests/d3d11/compute.c's shaders, compiled with vkd3d-compiler 2.1 (tests/d3d11/compute.sh), which
// does not compile UAV counters (X2's precompiled shaders exercise them).

cbuffer Params : register(b0) { uint4 scale; };
Buffer<float4> input : register(t0);
RWBuffer<float> typed_out : register(u0);
RWByteAddressBuffer raw_out : register(u1);
RWStructuredBuffer<uint> items : register(u2);
RWTexture2D<float4> image : register(u3);

[numthreads(4, 1, 1)]
void cs_write(uint3 id : SV_DispatchThreadID) {
    typed_out[id.x] = input[id.x].x * scale.x;
    raw_out.Store(id.x * 4, id.x + 100);
    items[id.x] = id.x * 2;
    image[uint2(id.x, 0)] = float4(id.x, 1, 2, 3);
}

// Reads the first dispatch's typed output, which it must see.
Buffer<float> previous : register(t0);
RWStructuredBuffer<float> doubled : register(u0);

[numthreads(8, 1, 1)]
void cs_read(uint3 id : SV_DispatchThreadID) {
    doubled[id.x] = previous[id.x] * 2;
}
