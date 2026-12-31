// dxc -T cs_6_6 -E main -Fo nonuniform_sample.cs.dxil nonuniform_sample.cs.hlsl
// Exercise the two descriptor indices independently and together.
RWByteAddressBuffer results : register(u0);
[numthreads(64, 1, 1)]
void main(uint id : SV_DispatchThreadID)
{
    Texture2D<float> fixedImage = ResourceDescriptorHeap[0];
    Texture2D<float> image = ResourceDescriptorHeap[NonUniformResourceIndex(id & 1)];
    SamplerComparisonState fixedSampler = SamplerDescriptorHeap[0];
    SamplerComparisonState samplerChoice = SamplerDescriptorHeap[NonUniformResourceIndex((id >> 1) & 1)];
    float2 uv = (float2(id & 7, id >> 3) + 0.5) / 8.0;
    float4 samples = float4(fixedImage.SampleCmpLevelZero(fixedSampler, uv, 0.5),
                            image.SampleCmpLevelZero(fixedSampler, uv, 0.5),
                            fixedImage.SampleCmpLevelZero(samplerChoice, uv, 0.5),
                            image.SampleCmpLevelZero(samplerChoice, uv, 0.5));
    results.Store4(id * 16, asuint(samples));
}
