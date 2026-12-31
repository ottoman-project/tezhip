// tests/d3d12/fused.c's program, compiled plain and with P defined as precise (fused.py). With i[0] = i[1] = 1 + 2^-12 and
// i[2] = 1 + 2^-11, the product rounded alone is i[2] exactly, and rounded with the sum it leaves 2^-24.
#ifndef P
#define P
#endif
StructuredBuffer<float> i : register(t0);
RWStructuredBuffer<float> o : register(u0);
// A long program: 900 times, 3, 5 or 7 added in turn and then 1: 5400.
[numthreads(1, 1, 1)] void many()
{
    float v = 0;
    [unroll] for (uint k = 0; k < 900; k++) { v = mad(v, i[4], i[5 + k % 3]); v = mad(i[4], v, i[4]); }
    o[0] = v;
}
void sums()
{
    P float added = i[0] * i[1] + i[3];                             // i[3] = -i[2]
    P float less = i[0] * i[1] - i[2];
    P float from = i[2] - i[0] * i[1];
    P float dotted = dot(float2(i[4], i[0]), float2(i[3], i[1]));   // i[4] = 1
    P float whole = i[5] * i[6] + i[7];
    P float rest = i[7] - i[5] * i[6];
    P float joined = mad(i[0], i[1], i[3]);
    o[0] = added; o[1] = less; o[2] = from; o[3] = dotted; o[4] = whole; o[5] = rest; o[6] = joined;
}
[numthreads(1, 1, 1)] void main() { sums(); }
// The same in pixel programs, over one pixel: one that writes its depth is not fused.
float4 cover(uint v : SV_VertexID) : SV_Position { return float4(v == 1 ? 3 : -1, v == 2 ? 3 : -1, 0.5, 1); }
void pixel() { sums(); }
float depth() : SV_Depth { sums(); return 0.5; }
