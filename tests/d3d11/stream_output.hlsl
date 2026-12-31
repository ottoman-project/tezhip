// Stream output (tests/d3d11/stream_output.c): a vertex stage passing its point on, a geometry stage passing its point on
// (both captured through stream output declarations), and a pixel stage writing the point's value.

struct Point {
    float4 position : SV_Position;
    float4 value : VALUE;
};

Point vs_main(float4 position : POSITION, float4 value : VALUE) {
    Point o;
    o.position = position;
    o.value = value;
    return o;
}

[maxvertexcount(1)]
void gs_main(point Point p[1], inout PointStream<Point> stream) { stream.Append(p[0]); }

float4 ps_main(Point p) : SV_Target { return p.value; }
