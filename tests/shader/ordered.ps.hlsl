// dxc -T ps_6_6 -E main -Fo ordered.ps.dxil ordered.ps.hlsl
// A heap-indexed rasterizer-ordered view. The old value must be read
// before this invocation updates the same pixel.
void main(float4 pos : SV_Position)
{
    RasterizerOrderedTexture2D<uint> target = ResourceDescriptorHeap[0];
    uint2 pixel = uint2(pos.xy);
    target[pixel] = target[pixel] + 1;
}
