// tests/d3d12/recast.c's program (dxc -T cs_6_0 -Fo tests/d3d12/recast.dxil tests/d3d12/recast.hlsl): sample 3 of texel (5, 6) of
// two float views and an integer one of a multisampled texture.
Texture2DMS<float4> f : register(t0);
Texture2DMS<float4> g : register(t1);
Texture2DMS<uint4> u : register(t2);
RWByteAddressBuffer o : register(u0);
[numthreads(1, 1, 1)] void main()
{
    o.Store4(0, asuint(f.Load(int2(5, 6), 3)));
    o.Store4(16, asuint(g.Load(int2(5, 6), 3)));
    o.Store4(32, u.Load(int2(5, 6), 3));
}
