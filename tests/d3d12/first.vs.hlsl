// dxc -T vs_6_0 -E main -Qstrip_debug -Qstrip_reflect -Fo first.vs.dxil first.vs.hlsl
// The active vertices share an extent and a mask with the first vertex.
float4 main(uint v : SV_VertexID) : SV_Position
{
    uint lo = WaveActiveMin(v);
    uint hi = WaveActiveMax(v);
    uint mask = WaveActiveBitOr(1u << (v & 31));
    return float4(float(WaveReadLaneFirst(v)) - float(v), float(hi - lo), float(mask & 1), 1);
}
