// tests/d3d12/pipelines.c's stages (pipelines_dxil.py).
cbuffer Constants : register(b0) { float4 color; };

struct Varyings {
    float4 position : SV_Position;
    float3 corner : CORNER;
    noperspective float3 flatly : FLATLY;
    nointerpolation uint id : ID;
    nointerpolation float2 pair : PAIR;
};

// A triangle over the whole target, its corners at depth 0.5 and of different w.
Varyings vs_main(uint id : SV_VertexID) {
    float2 p = float2((id << 1) & 2, id & 2) * float2(2, -2) + float2(-1, 1);
    float w = id == 0 ? 1 : id == 1 ? 2 : 4;
    Varyings o;
    o.position = float4(p, 0.5, 1) * w;
    o.corner = float3(id == 0, id == 1, id == 2);
    o.flatly = o.corner;
    o.id = 10 + 30 * id;
    o.pair = float2(id, 5 - id);
    return o;
}

float4 ps_color() : SV_Target { return color; }

float largest(float3 v) { return max(abs(v.x), max(abs(v.y), abs(v.z))); }

// How far barycentrics are from attributes that are each corner's own (100 times, so 1/25500 shows), and one of them.
float4 ps_bary(Varyings v, float3 b : SV_Barycentrics0, noperspective float3 n : SV_Barycentrics1) : SV_Target {
    return float4(100 * largest(b - v.corner), 100 * largest(n - v.flatly), b.y, 1);
}

// Each corner's flat values, read at it; alpha the plain read's.
float4 ps_corner(Varyings v) : SV_Target {
    uint3 ids = uint3(GetAttributeAtVertex(v.id, 0), GetAttributeAtVertex(v.id, 1), GetAttributeAtVertex(v.id, 2));
    float2 pair = GetAttributeAtVertex(v.pair, 2);
    return float4(ids.x + (pair.x == 2 && pair.y == 3 ? 0 : 1), ids.y, ids.z, v.id) / 255;
}

[numthreads(1, 1, 1)] void cs_none() {}
