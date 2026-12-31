// tests/d3d11/rows.c's shaders, compiled with vkd3d-compiler 2.1 (tests/d3d11/rows.sh): each stage reads one constant row by
// index, and the pixel's channels carry them (a row's four words must agree, else -1).
cbuffer Rows : register(b0) { float4 rows[256]; };
cbuffer Pick : register(b1) { uint4 pick; };

float row() { float4 r = rows[pick.x]; return all(r == r.xxxx) ? r.x : -1; }

struct Vertex { float4 position : SV_Position; float4 read : READ; };

Vertex vs_main(uint id : SV_VertexID) {
    Vertex o;
    o.position = float4(id == 1 ? 3 : -1, id == 2 ? 3 : -1, 0, 1);
    o.read = float4(row(), 0, 0, 0);
    return o;
}

struct Factors { float edge[3] : SV_TessFactor; float inside : SV_InsideTessFactor; };
Factors hs_patch() { Factors f; f.edge[0] = f.edge[1] = f.edge[2] = f.inside = 1; return f; }
[domain("tri")] [partitioning("integer")] [outputtopology("triangle_cw")] [outputcontrolpoints(3)] [patchconstantfunc("hs_patch")]
Vertex hs_main(InputPatch<Vertex, 3> p, uint k : SV_OutputControlPointID) { Vertex o = p[k]; o.read.y = row(); return o; }

[domain("tri")] Vertex ds_main(Factors f, float3 at : SV_DomainLocation, const OutputPatch<Vertex, 3> p) {
    Vertex o;
    o.position = p[0].position * at.x + p[1].position * at.y + p[2].position * at.z;
    o.read = p[0].read;
    o.read.z = row();
    return o;
}

[maxvertexcount(3)] void gs_main(triangle Vertex p[3], inout TriangleStream<Vertex> s) {
    for (int k = 0; k < 3; k++) { Vertex o = p[k]; o.read.w = row(); s.Append(o); }
}

struct Pixel { float4 read : SV_Target0; float4 own : SV_Target1; };
Pixel ps_main(Vertex i) { Pixel o; o.read = i.read; o.own = row(); return o; }
