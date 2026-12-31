// Clip and cull distances read as inputs (tests/d3d11/distances.c): by a pass-through geometry stage copying its whole
// vertex, by one taking a component, and by a pixel stage.

cbuffer Distances : register(b0) { float2 clip; float cull; };

struct Vertex {
    float4 position : SV_Position;
    float2 clip : SV_ClipDistance;
    float cull : SV_CullDistance;
};

// One triangle over the whole target, its distances the constant buffer's.
Vertex vs_main(uint id : SV_VertexID) {
    Vertex o;
    o.position = float4(id == 2 ? 3.0 : -1.0, id == 1 ? 3.0 : -1.0, 0.5, 1);
    o.clip = clip;
    o.cull = cull;
    return o;
}

[maxvertexcount(3)]
void gs_pass(triangle Vertex v[3], inout TriangleStream<Vertex> stream) {
    for (uint k = 0; k < 3; ++k)
        stream.Append(v[k]);
}

// The second clip distance first, the first replaced by 1; the cull distance doubled.
[maxvertexcount(3)]
void gs_swap(triangle Vertex v[3], inout TriangleStream<Vertex> stream) {
    for (uint k = 0; k < 3; ++k) {
        Vertex o = v[k];
        o.clip = float2(v[k].clip.y, 1);
        o.cull = 2 * v[k].cull;
        stream.Append(o);
    }
}

float4 ps_read(Vertex i) : SV_Target { return float4(i.clip, i.cull, 1); }
