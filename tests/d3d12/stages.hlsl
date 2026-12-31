// Geometry, hull and domain stages (tests/d3d12/stages.c): each draw fills `rect` (left, top, right, bottom in clip space),
// and each stage writes its own channel from the root constants: vertex red, hull green, domain blue, geometry alpha.
cbuffer constants : register(b0) { float4 rect; float4 tint; };

struct Vertex {
    float4 position : SV_Position;
    float4 color : COLOR;
};

float4 corner(uint k) { return float4(k & 1 ? rect.z : rect.x, k & 2 ? rect.w : rect.y, 0, 1); }

Vertex vs_main(uint id : SV_VertexID) {
    Vertex o;
    o.position = corner(id);
    o.color = float4(tint.x, 0, 0, 0);
    return o;
}

struct Factors {
    float edges[4] : SV_TessFactor;
    float inside[2] : SV_InsideTessFactor;
    float green : GREEN;
};

Factors hs_factors() {
    Factors f;
    f.edges[0] = 3; f.edges[1] = 3; f.edges[2] = 3; f.edges[3] = 3;
    f.inside[0] = 3; f.inside[1] = 3;
    f.green = tint.y;
    return f;
}

[domain("quad")]
[outputcontrolpoints(4)]
[outputtopology("triangle_cw")]
[partitioning("integer")]
[patchconstantfunc("hs_factors")]
Vertex hs_main(InputPatch<Vertex, 4> patch, uint i : SV_OutputControlPointID) {
    Vertex o;
    o.position = patch[i].position;
    o.color = patch[i].color;
    return o;
}

[domain("quad")]
Vertex ds_main(Factors f, float2 t : SV_DomainLocation, const OutputPatch<Vertex, 4> patch) {
    Vertex o;
    o.position = lerp(lerp(patch[0].position, patch[1].position, t.x), lerp(patch[2].position, patch[3].position, t.x), t.y);
    o.color = float4(patch[0].color.x, f.green, tint.z, 0);
    return o;
}

// A point's rectangle.
[maxvertexcount(4)]
void gs_point(point Vertex v[1], inout TriangleStream<Vertex> stream) {
    for (uint k = 0; k < 4; ++k) {
        Vertex o;
        o.position = corner(k);
        o.color = float4(v[0].color.x, 0, 0, tint.w);
        stream.Append(o);
    }
}

// The domain stage's triangles.
[maxvertexcount(3)]
void gs_triangle(triangle Vertex v[3], inout TriangleStream<Vertex> stream) {
    for (uint k = 0; k < 3; ++k) {
        Vertex o;
        o.position = v[k].position;
        o.color = float4(v[k].color.xyz, tint.w);
        stream.Append(o);
    }
}

float4 ps_main(Vertex v) : SV_Target { return v.color; }
