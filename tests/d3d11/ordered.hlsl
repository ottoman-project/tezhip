// tests/d3d11/ordered.c's: instances covering the target, each folding its number into every pixel through ordered views.
RasterizerOrderedTexture2D<uint> folded : register(u0);
RasterizerOrderedTexture2D<uint4> bytes : register(u1);

float4 vs_main(uint id : SV_VertexID, uint instance : SV_InstanceID, nointerpolation out uint number : NUMBER) : SV_Position
{
    number = instance;
    return float4(id == 1 ? 3 : -1, id == 2 ? -3 : 1, 0.5, 1);
}

// The accesses in the program's own straight line.
void ps_straight(float4 position : SV_Position, nointerpolation uint number : NUMBER)
{
    uint2 at = uint2(position.xy);
    folded[at] = folded[at] * 3 + number + 1;
    bytes[at] = (bytes[at] * 5 + number + uint4(1, 2, 3, 4)) & 255;
}

// Inside a branch, with work around it.
void ps_branch(float4 position : SV_Position, nointerpolation uint number : NUMBER)
{
    uint2 at = uint2(position.xy);
    uint work = number;
    for (uint i = 0; i < (at.x & 7) + 1; i++) work = work * 1664525 + 1013904223;
    if ((number + at.x) % 4 != 0 || work == 1)
    {
        folded[at] = folded[at] * 3 + number + 1;
        if (number & 1) bytes[at] = (bytes[at] * 5 + number + uint4(1, 2, 3, 4)) & 255;
    }
}

// After a return some fragments take.
void ps_return(float4 position : SV_Position, nointerpolation uint number : NUMBER)
{
    uint2 at = uint2(position.xy);
    if ((number + at.y) % 3 == 0) return;
    folded[at] = folded[at] * 3 + number + 1;
    bytes[at] = (bytes[at] * 5 + number + uint4(1, 2, 3, 4)) & 255;
}
