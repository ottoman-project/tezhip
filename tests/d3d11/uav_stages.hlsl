// tests/d3d11/uav_stages.c's stages (tests/d3d11/uav_stages.sh): every stage writes through UAVs past 11_0's 8 slots,
// the graphics stages through the output merger's.
RWByteAddressBuffer vs_out : register(u60);
RWByteAddressBuffer gs_out : register(u40);
RWByteAddressBuffer ps_out : register(u63);
RWByteAddressBuffer cs_out : register(u50);

struct V { float4 p : SV_Position; };

// A full-target triangle; each vertex stores its id plus 100 at its own word.
V vs_main(uint id : SV_VertexID) {
    vs_out.Store(4 * id, id + 100);
    float2 p = float2((id << 1) & 2, id & 2);
    V v;
    v.p = float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
    return v;
}

// Passes the triangle on; each primitive stores its id plus 200.
[maxvertexcount(3)]
void gs_main(triangle V input[3], uint primitive : SV_PrimitiveID, inout TriangleStream<V> output) {
    gs_out.Store(4 * primitive, primitive + 200);
    for (uint k = 0; k < 3; ++k) output.Append(input[k]);
}

// Each pixel of the 4 x 4 target stores its index plus 400 at its own word.
float4 ps_main(V v) : SV_Target {
    uint2 q = uint2(v.p.xy);
    ps_out.Store(4 * (q.y * 4 + q.x), q.y * 4 + q.x + 400);
    return float4(0, 1, 0, 1);
}

// Each thread stores its id plus 300.
[numthreads(4, 1, 1)]
void cs_main(uint id : SV_DispatchThreadID) { cs_out.Store(4 * id, id + 300); }
