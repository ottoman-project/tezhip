// Geometry streams (tests/d3d11/streams.c): each point gives stream 0 one point in the target's left half and stream 1 two in
// its right half.

struct Near {
    float4 position : SV_Position;
    float4 value : VALUE;
};

struct Far {
    float4 value : OTHER;
    float4 position : SV_Position;
};

float4 vs_main(uint id : SV_VertexID) : POSITION { return float4(id, 0, 0, 1); }

[maxvertexcount(3)]
void gs_main(point float4 p[1] : POSITION, inout PointStream<Near> zero, inout PointStream<Far> one) {
    Near n;
    n.position = float4(-0.5, 0, 0, 1);
    n.value = float4(1, 0, p[0].x, 1);
    zero.Append(n);
    Far f;
    f.position = float4(0.5, 0, 0, 1);
    f.value = float4(0, 1, p[0].x, 1);
    one.Append(f);
    f.value = float4(0, 1, p[0].x + 0.5, 1);
    one.Append(f);
}

float4 ps_near(Near n) : SV_Target { return n.value; }
float4 ps_far(Far f) : SV_Target { return f.value; }
