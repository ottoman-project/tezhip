// A viewport index past the viewports set (tests/d3d11/viewports.c): a full-target triangle, a geometry stage sending
// it to the viewport the constant buffer names, and a pixel stage storing the index it reads, plus one.
cbuffer draw : register(b0) { uint index; };

struct vout { float4 p : SV_Position; };
struct gout { float4 p : SV_Position; uint viewport : SV_ViewportArrayIndex; };

vout vs_main(uint id : SV_VertexID) {
    vout o;
    float2 p = float2((id << 1) & 2, id & 2);
    o.p = float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}

[maxvertexcount(3)]
void gs_main(triangle vout i[3], inout TriangleStream<gout> s) {
    for (uint k = 0; k < 3; ++k) {
        gout o;
        o.p = i[k].p;
        o.viewport = index;
        s.Append(o);
    }
}

uint4 ps_main(float4 p : SV_Position, uint viewport : SV_ViewportArrayIndex) : SV_Target { return uint4(viewport + 1, 0, 0, 0); }
