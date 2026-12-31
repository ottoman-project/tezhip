// Clip distances through tessellation and a geometry stage (tests/d3d11/tess_clip.c), as X2's test_clip_distance
// draws them: each stage's constant buffer (b0) chooses its clip distance from its own value or passes the vertices'.

cbuffer Constants : register(b0) { uint use_constant; float clip_distance; float factor; };

struct Input {
    float4 position : POSITION;
    float distance : CLIP_DISTANCE0;
};

struct Vertex {
    float4 position : SV_Position;
    float user_clip : CLIP_DISTANCE;
    float clip : SV_ClipDistance;
};

Vertex vs_main(Input i) {
    Vertex o;
    o.position = i.position;
    o.user_clip = i.distance;
    o.clip = use_constant ? clip_distance : i.distance;
    return o;
}

struct Factors {
    float edges[4] : SV_TessFactor;
    float inside[2] : SV_InsideTessFactor;
};

Factors hs_factors() {
    Factors f;
    f.edges[0] = factor;
    f.edges[1] = factor;
    f.edges[2] = factor;
    f.edges[3] = factor;
    f.inside[0] = factor;
    f.inside[1] = factor;
    return f;
}

[domain("quad")]
[outputcontrolpoints(4)]
[outputtopology("triangle_cw")]
[partitioning("pow2")]
[patchconstantfunc("hs_factors")]
Vertex hs_main(InputPatch<Vertex, 4> patch, uint i : SV_OutputControlPointID) {
    Vertex o;
    o.position = patch[i].position;
    o.user_clip = patch[i].user_clip;
    o.clip = patch[i].user_clip;
    return o;
}

float4 bilinear4(float4 a, float4 b, float4 c, float4 d, float2 t) { return lerp(lerp(a, b, t.x), lerp(c, d, t.x), t.y); }
float bilinear(float a, float b, float c, float d, float2 t) { return lerp(lerp(a, b, t.x), lerp(c, d, t.x), t.y); }

// The domain stage's clip distance from its constant buffer, the value Apple's back end crashed on in a geometry
// stage's mesh pipeline.
[domain("quad")]
Vertex ds_main(Factors f, float2 t : SV_DomainLocation, const OutputPatch<Vertex, 4> patch) {
    Vertex o;
    o.position = bilinear4(patch[0].position, patch[1].position, patch[2].position, patch[3].position, t);
    o.user_clip = bilinear(patch[0].user_clip, patch[1].user_clip, patch[2].user_clip, patch[3].user_clip, t);
    o.clip = bilinear(patch[0].clip, patch[1].clip, patch[2].clip, patch[3].clip, t);
    if (use_constant)
        o.clip = clip_distance;
    return o;
}

[maxvertexcount(3)]
void gs_main(triangle Vertex v[3], inout TriangleStream<Vertex> stream) {
    for (uint k = 0; k < 3; ++k) {
        Vertex o = v[k];
        o.clip = use_constant ? clip_distance : v[k].user_clip;
        stream.Append(o);
    }
}

float4 ps_main(float4 position : SV_Position) : SV_Target { return float4(0, 1, 0, 1); }
