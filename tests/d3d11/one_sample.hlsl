// one_sample.c's (tests/d3d11 and tests/d3d12): multisampled reads of textures of one sample, beside a 4x one.
Texture2DMS<float4> plain : register(t0);
Texture2DMSArray<float4> layers : register(t1);
Texture2DMS<float4> many : register(t2);
RWByteAddressBuffer words : register(u0);

[numthreads(1, 1, 1)]
void main()
{
    uint k, l, w, h, n, e;
    for (k = 0; k < 4; k++)
    {
        words.Store(4 * k, asuint(plain.Load(int2(k & 1, k >> 1), 0).x));
        for (l = 0; l < 2; l++)
            words.Store(16 + 16 * l + 4 * k, asuint(layers.Load(int3(k & 1, k >> 1, l), 0).x));
        words.Store(48 + 4 * k, asuint(many.Load(int2(k & 1, k >> 1), k).x));
    }
    plain.GetDimensions(w, h, n);
    words.Store4(64, uint4(w, h, n, asuint(plain.Load(int2(2, 0), 0).x)));
    layers.GetDimensions(w, h, e, n);
    words.Store4(80, uint4(w, h, e, n));
    many.GetDimensions(w, h, n);
    words.Store4(96, uint4(w, h, n, asuint(layers.Load(int3(0, 0, 2), 0).x)));
}
