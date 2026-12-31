// A rectangle from x0 to x1 across the target's height at depth z, drawn as a strip of four
// vertices from SV_VertexID; its color the pixel stage's.
cbuffer rectangle : register(b0)
{
    float x0;
    float x1;
    float z;
    float unused;
    float4 color;
};

float4 main(uint id : SV_VertexID) : SV_Position
{
    return float4((id & 1) ? x1 : x0, (id & 2) ? -1.0 : 1.0, z, 1.0);
}
