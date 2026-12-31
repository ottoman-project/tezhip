// tests/d3d11/layers.c's stages (tests/d3d11/layers.sh): vertex and domain stages choosing a layer or a viewport
// (D3D11.3's VPAndRTArrayIndexFromAnyShaderFeedingRasterizer).
cbuffer choice : register(b0) { uint layer; uint viewport; };

float4 corner(uint id) {
    float2 p = float2((id << 1) & 2, id & 2);
    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
}

struct Layered { float4 p : SV_Position; uint l : SV_RenderTargetArrayIndex; };
Layered vs_layer(uint id : SV_VertexID) {
    Layered v;
    v.p = corner(id);
    v.l = layer;
    return v;
}

struct Viewed { float4 p : SV_Position; uint v : SV_ViewportArrayIndex; };
Viewed vs_viewport(uint id : SV_VertexID) {
    Viewed v;
    v.p = corner(id);
    v.v = viewport;
    return v;
}

float4 ps_main(float4 p : SV_Position) : SV_Target { return float4(0, 1, 0, 1); }

// A patch of the same triangle, its domain stage choosing the layer.
struct Point { float4 p : POSITION; };
Point vs_patch(uint id : SV_VertexID) {
    Point c;
    c.p = corner(id);
    return c;
}

struct Factors { float edges[3] : SV_TessFactor; float inside : SV_InsideTessFactor; };
Factors hs_factors(InputPatch<Point, 3> patch) {
    Factors f;
    f.edges[0] = 1;
    f.edges[1] = 1;
    f.edges[2] = 1;
    f.inside = 1;
    return f;
}

[domain("tri")]
[partitioning("integer")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(3)]
[patchconstantfunc("hs_factors")]
Point hs_main(InputPatch<Point, 3> patch, uint i : SV_OutputControlPointID) { return patch[i]; }

[domain("tri")]
Layered ds_layer(Factors f, float3 b : SV_DomainLocation, const OutputPatch<Point, 3> patch) {
    Layered o;
    o.p = patch[0].p * b.x + patch[1].p * b.y + patch[2].p * b.z;
    o.l = layer;
    return o;
}
