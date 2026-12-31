// A geometry stage writing SV_PrimitiveID (tests/d3d11/primitive_ids.c), which the pixel stage reads.

struct Vertex { float4 position : SV_Position; };

// Two triangles over the target: the upper left, then the lower right (clockwise).
Vertex vs_main(uint id : SV_VertexID) {
    const float2 corners[6] = {float2(-1, -1), float2(-1, 1), float2(1, 1), float2(-1, -1), float2(1, 1), float2(1, -1)};
    Vertex o;
    o.position = float4(corners[id], 0.5, 1);
    return o;
}

struct Primitive {
    float4 position : SV_Position;
    uint id : SV_PrimitiveID;
};

// Each triangle as it came, its primitive id 10 + 2 x the input's.
[maxvertexcount(3)]
void gs_main(triangle Vertex v[3], uint input : SV_PrimitiveID, inout TriangleStream<Primitive> stream) {
    for (uint k = 0; k < 3; ++k) {
        Primitive o;
        o.position = v[k].position;
        o.id = 10 + 2 * input;
        stream.Append(o);
    }
}

float4 ps_main(uint id : SV_PrimitiveID) : SV_Target { return float4(id, 0, 0, 1); }
