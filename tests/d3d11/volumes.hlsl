// tests/d3d11/volumes.c's shader, compiled with vkd3d-compiler 2.1 (tests/d3d11/volumes.sh).

Texture3D<float4> volume : register(t0);
Texture1DArray<float4> strip : register(t1);
RWBuffer<float4> values : register(u0);
RWTexture3D<float4> written : register(u1);

[numthreads(1, 1, 1)]
void cs_main() {
    values[0] = volume.Load(int4(1, 2, 3, 0));
    values[1] = strip.Load(int3(5, 1, 0));
    written[uint3(2, 1, 3)] = float4(0.25, 0.5, 0.75, 1);
}
