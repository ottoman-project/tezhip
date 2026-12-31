// A quad covering the target, drawn as a triangle strip of four vertices from SV_VertexID.
float4 main(uint id : SV_VertexID) : SV_Position
{
    return float4((id & 1) * 2.0 - 1.0, (id >> 1) * -2.0 + 1.0, 0.0, 1.0);
}
