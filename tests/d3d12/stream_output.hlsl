// Stream output (tests/d3d12/stream_output.c): a vertex stage making points from SV_VertexID and root constants, and a
// geometry stage passing them on with a root constant added; both captured through pipelines' StreamOutput.
cbuffer constants : register(b0) { float4 scale; };

struct Point {
    float4 position : SV_Position;
    float4 value : VALUE;
};

Point vs_main(uint id : SV_VertexID) {
    Point o;
    o.position = float4(id * scale.x, scale.y, 0.0, 1.0);
    o.value = float4(id, scale.z, scale.w, 0.0);
    return o;
}

[maxvertexcount(1)]
void gs_main(point Point p[1], inout PointStream<Point> stream) {
    Point o = p[0];
    o.value.w = scale.x + 100.0;
    stream.Append(o);
}
