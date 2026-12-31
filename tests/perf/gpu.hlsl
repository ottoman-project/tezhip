// Compute shapes of real renderers at 3840 x 2160, which gpu.c times.
Texture2D<float4> color : register(t0);
Texture2D<float> depth : register(t1);
Texture2DMS<float4> many : register(t2);
StructuredBuffer<float4> weights : register(t3);
ByteAddressBuffer raws : register(t4);
RWTexture2D<float4> target : register(u0);
RWTexture2D<float> scratch : register(u1);
RWStructuredBuffer<float4> bodies : register(u2);
[numthreads(8, 8, 1)] void blur(uint3 id : SV_DispatchThreadID)    // a 3 x 3 filter
{ float4 c = 0; [unroll] for (int y = -1; y <= 1; y++) [unroll] for (int x = -1; x <= 1; x++) c += color.Load(int3(int2(id.xy) + int2(x, y), 0)); target[id.xy] = c / 9; }
[numthreads(8, 8, 1)] void bilateral(uint3 id : SV_DispatchThreadID)    // a depth-aware upsample or ambient occlusion filter
{ float d = depth.Load(int3(id.xy, 0)); float4 c = 0; float w = 0; [unroll] for (int k = -3; k <= 3; k++) { int3 p = int3(int2(id.xy) + int2(k, 0), 0); float v = exp2(-abs(depth.Load(p) - d) * 64 - k * k * 0.2); c += color.Load(p) * v; w += v; } target[id.xy] = c / w; }
[numthreads(8, 8, 1)] void copy(uint3 id : SV_DispatchThreadID) { target[id.xy] = color.Load(int3(id.xy, 0)) * 0.5; }
[numthreads(8, 8, 1)] void inout_(uint3 id : SV_DispatchThreadID) { scratch[id.xy] = scratch[id.xy] * 0.5 + scratch[id.xy ^ 1] * 0.25; }
[numthreads(8, 8, 1)] void resolve(uint3 id : SV_DispatchThreadID) { float4 c = 0; for (int s = 0; s < 4; s++) { float4 v = many.Load(id.xy, s); c += v / (1 + v.x); } target[id.xy] = c; }
[numthreads(64, 1, 1)] void nbody(uint3 id : SV_DispatchThreadID)    // structured buffer reads: 16,384 bodies, 256 neighbours
{ float3 p = bodies[id.x].xyz, a = 0; for (uint k = 0; k < 256; k++) { float3 r = weights[(id.x + k * 61) & 16383].xyz - p; a += r * rsqrt(dot(r, r) + 0.01); } bodies[id.x] = float4(p + a * 1e-6, 1); }
groupshared float4 tile[128];
[numthreads(128, 1, 1)] void tiles(uint3 id : SV_DispatchThreadID, uint at : SV_GroupIndex)    // all pairs through groupshared tiles, unrolled
{ float3 p = bodies[id.x].xyz, a = 0; [loop] for (uint t = 0; t < 16; t++) { tile[at] = weights[t * 128 + at]; GroupMemoryBarrierWithGroupSync(); [unroll] for (uint k = 0; k < 64; k++) { float3 r = tile[2 * k].xyz - p; float v = rsqrt(dot(r, r) + 0.01); a = mad(r, v * v * v, a); } GroupMemoryBarrierWithGroupSync(); } bodies[id.x] = float4(p + a * 1e-6, 1); }
[numthreads(8, 8, 1)] void lights(uint3 id : SV_DispatchThreadID)    // clustered lights: raw index list, structured lights
{ float4 c = color.Load(int3(id.xy, 0)); uint at = ((id.x >> 6) + (id.y >> 6) * 60) * 32; float3 sum = 0; for (uint k = 0; k < 8; k++) { uint i = raws.Load(at + 4 * k) & 1023; float4 l = weights[i]; float3 r = l.xyz - float3(id.xy, 0) * 1e-3; sum += c.xyz * saturate(1 - dot(r, r)); } target[id.xy] = float4(sum, 1); }
cbuffer Lights : register(b0) { struct { float4 at; float4 tint; } lamp[8]; float4 ambient; float4 bones[192]; };
[numthreads(8, 8, 1)] void consts(uint3 id : SV_DispatchThreadID)    // eight lights from constants, unrolled
{ float3 n = normalize(float3(id.xy * 1e-3, 1)); float4 c = ambient; [unroll] for (int k = 0; k < 8; k++) { float3 d = lamp[k].at.xyz - n; c += lamp[k].tint * saturate(dot(n, normalize(d))) * lamp[k].at.w; } target[id.xy] = c; }
[numthreads(8, 8, 1)] void skin(uint3 id : SV_DispatchThreadID)    // four bones a vertex, by index
{ float4 q = float4(id.xy * 1e-3, 1, 1); float3 p = 0; [unroll] for (uint k = 0; k < 4; k++) { uint b = ((id.x * 7 + id.y + k * 13) & 63) * 3; p += 0.25 * float3(dot(q, bones[b]), dot(q, bones[b + 1]), dot(q, bones[b + 2])); } target[id.xy] = float4(p, 1); }
struct Spot { float3 at; float radius; float3 tint; float power; float3 way; float edge; float2 cone; uint2 flags; };
StructuredBuffer<Spot> spots : register(t5);
[numthreads(8, 8, 1)] void cluster(uint3 id : SV_DispatchThreadID)    // clustered spot lights: several members a light
{ float4 c = color.Load(int3(id.xy, 0)); uint at = ((id.x >> 6) + (id.y >> 6) * 60) * 32; float3 sum = 0; for (uint k = 0; k < 8; k++) { uint i = raws.Load(at + 4 * k) & 1023; float3 r = spots[i].at - float3(id.xy, 0) * 1e-3; float n = rsqrt(dot(r, r)); float f = saturate(spots[i].radius * n) * saturate((dot(r * n, spots[i].way) - spots[i].cone.y) * spots[i].cone.x); sum += c.xyz * spots[i].tint * f; } target[id.xy] = float4(sum, 1); }
