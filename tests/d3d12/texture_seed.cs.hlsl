// dxc -T cs_6_6 -E main -Fo texture_seed.cs.dxil texture_seed.cs.hlsl
// Initialize the ordinary view. Some texels have a larger low word but a smaller high word.
[numthreads(1, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    RWTexture2D<uint2> target = ResourceDescriptorHeap[0];
    target[id.xy] = uint2(0x80000000u | id.x, 3u + id.x % 3u);
}
