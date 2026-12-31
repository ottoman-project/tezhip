// Cull distances (tests/d3d11/culls.c): two a vertex from its data, written by the vertex stage, or handed on as a
// varying and written by a geometry stage; the pixel stage writes green.
struct vin { float2 p : POSITION; float2 cull : CULL; };
struct vout { float4 p : SV_Position; float2 cull : SV_CullDistance; };
struct vpass { float4 p : SV_Position; float2 cull : CULL; };

vout vs_main(vin i) {
    vout o;
    o.p = float4(i.p, 0, 1);
    o.cull = i.cull;
    return o;
}

vpass vs_pass(vin i) {
    vpass o;
    o.p = float4(i.p, 0, 1);
    o.cull = i.cull;
    return o;
}

[maxvertexcount(3)]
void gs_main(triangle vpass i[3], inout TriangleStream<vout> s) {
    for (uint k = 0; k < 3; ++k) {
        vout o;
        o.p = i[k].p;
        o.cull = i[k].cull;
        s.Append(o);
    }
}

float4 ps_main(float4 p : SV_Position) : SV_Target { return float4(0, 1, 0, 1); }
