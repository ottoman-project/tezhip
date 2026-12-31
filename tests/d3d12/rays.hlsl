// tests/d3d12/rays.c's library (tests/d3d12/rays.py): 8 x 8 rays along +z, one a unit square, over four 4 x 4 quadrants: triangles, a
// procedural circle, triangles whose any-hit shader ignores odd columns, and nothing.
#define RS "RootConstants(num32BitConstants=2, b0), UAV(u0), SRV(t1), DescriptorTable(SRV(t0), SRV(t2)), StaticSampler(s0, filter=FILTER_MIN_MAG_MIP_POINT)"
#define LRS "RootFlags(LOCAL_ROOT_SIGNATURE), RootConstants(num32BitConstants=3, b0, space=1), SRV(t0, space=1), DescriptorTable(SRV(t1, space=1, numDescriptors=2))"

struct Payload { uint4 value; uint depth; };
struct Circle { float2 at; };
struct Call { uint value; };

cbuffer Launch : register(b0) { uint by_root; uint flags; };
RWStructuredBuffer<uint4> result : register(u0);
RaytracingAccelerationStructure scene : register(t0);
RaytracingAccelerationStructure root_scene : register(t1);
Texture2D<float4> image : register(t2);
SamplerState nearest : register(s0);

cbuffer Record : register(b0, space1) { uint tint; uint2 more; };
StructuredBuffer<uint> root_words : register(t0, space1);
Buffer<uint> table_words[2] : register(t1, space1);

void trace(float3 origin, uint miss, inout Payload p) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = float3(0, 0, 1);
    ray.TMin = 0;
    ray.TMax = 100;
    if (by_root != 0) TraceRay(root_scene, flags, 0xff, 0, 1, miss, ray, p);
    else TraceRay(scene, flags, 0xff, 0, 1, miss, ray, p);
}

[shader("raygeneration")]
void gen() {
    uint2 at = DispatchRaysIndex().xy;
    Payload p;
    p.value = 0;
    p.depth = 0;
    trace(float3(at + 0.5, -1), 0, p);
#ifdef INLINE_QUERY
    // Trace the same ray inline. Only the triangle hit groups add 10000 to
    // the tint. Their any-hit shader ignores odd columns on nonopaque faces.
    RayDesc ray;
    ray.Origin = float3(at + 0.5, -1);
    ray.Direction = float3(0, 0, 1);
    ray.TMin = 0;
    ray.TMax = 100;
    RayQuery<RAY_FLAG_NONE> q;
    if (by_root != 0) q.TraceRayInline(root_scene, flags, 0xff, ray);
    else q.TraceRayInline(scene, flags, 0xff, ray);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && (at.x & 1) == 0) q.CommitNonOpaqueTriangleHit();
    }
    if ((q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) != (p.value.y >= 10000)) p.value.w = 0xbad;
#endif
    Call c;
    c.value = at.x;
    CallShader(1, c);
    p.value.w += c.value;
    result[at.y * DispatchRaysDimensions().x + at.x] = p.value;
}

[shader("miss")]
void sky(inout Payload p) { p.value = uint4(1, tint, more.y, p.depth); }

// The second ray's: it adds 1,000.
[shader("miss")]
void clear(inout Payload p) { p.value.x += 1000 + tint; }

[shader("closesthit")]
void triangles(inout Payload p, BuiltInTriangleIntersectionAttributes a) {
    p.value = uint4(100 + 10 * InstanceID() + PrimitiveIndex() + 1000000 * InstanceIndex(), tint + (HitKind() == HIT_KIND_TRIANGLE_FRONT_FACE ? 10000 : 20000),
        root_words[1] + 100 * table_words[more.x][1], uint(RayTCurrent() * 100 + 0.5) * 100);
    // Texel (1, 0) is green 1.
    p.value.z += uint(image.SampleLevel(nearest, float2(0.75, 0.5), 0).y * 7 + 0.5) * 100000;
    if (p.depth == 0) {
        Payload q = p;
        q.depth = 1;
        trace(WorldRayOrigin() + float3(0, 0, 50), 1, q);
        p.value = q.value;
    }
}

[shader("anyhit")]
void odd(inout Payload p, BuiltInTriangleIntersectionAttributes a) {
    if (DispatchRaysIndex().x & 1) IgnoreHit();
}

[shader("intersection")]
void circle() {
    float2 at = ObjectRayOrigin().xy - 2;
    Circle c;
    c.at = at;
    if (dot(at, at) < 2) ReportHit(0.5 - ObjectRayOrigin().z, 7, c);
}

[shader("closesthit")]
void circled(inout Payload p, Circle c) {
    p.value = uint4(100 + 10 * InstanceID() + HitKind(), tint, uint((c.at.x + 2) * 10 + 0.5) + 100 * uint((c.at.y + 2) * 10 + 0.5), uint(RayTCurrent() * 100 + 0.5) * 100);
}

[shader("callable")]
void unused_call(inout Call c) { c.value = 99; }

[shader("callable")]
void doubled(inout Call c) { c.value = 2 * c.value + tint; }

#ifdef DECLARED
// The state object of rays.c, declared: rays.declared.dxil's.
GlobalRootSignature every = { RS };
LocalRootSignature record = { LRS };
SubobjectToExportsAssociation takers = { "record", "sky;clear;solid;holed;unused_call;doubled;box_group" };
TriangleHitGroup solid = { "", "triangles" };
TriangleHitGroup holed = { "odd", "triangles" };
ProceduralPrimitiveHitGroup box_group = { "", "circled", "circle" };
RaytracingShaderConfig sizes = { 20, 8 };
RaytracingPipelineConfig levels = { 2 };
#endif
