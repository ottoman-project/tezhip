// dxc -T cs_6_6 -E main -Fo bgra_store.cs.dxil bgra_store.cs.hlsl
// Unequal R and B distinguish the shader's logical order from storage order.
[numthreads(1, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    RWTexture2D<float4> output = ResourceDescriptorHeap[0];
    output[id.xy] = float4(17 + id.x, 74, 221 - id.x, 143) / 255.0f;
}
