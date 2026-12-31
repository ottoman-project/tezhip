// tests/d3d12/rays.c's inline launch (tests/d3d12/rays.py): rays.hlsl's rays as a compute program's queries. The any-hit shader's rule
// (odd columns ignored) and the circle are the program's own.
#define RS "RootConstants(num32BitConstants=2, b0), UAV(u0), SRV(t1), DescriptorTable(SRV(t0), SRV(t2)), StaticSampler(s0, filter=FILTER_MIN_MAG_MIP_POINT)"
cbuffer Launch : register(b0) { uint by_root; uint flags; };
RWStructuredBuffer<uint4> result : register(u0);
RaytracingAccelerationStructure scene : register(t0);
RaytracingAccelerationStructure root_scene : register(t1);

[RootSignature(RS)]
[numthreads(8, 8, 1)]
void main(uint3 at : SV_DispatchThreadID) {
    RayDesc ray;
    ray.Origin = float3(at.xy + 0.5, -1);
    ray.Direction = float3(0, 0, 1);
    ray.TMin = 0;
    ray.TMax = 100;
    RayQuery<RAY_FLAG_NONE> q;
    if (by_root != 0) q.TraceRayInline(root_scene, flags, 0xff, ray);
    else q.TraceRayInline(scene, flags, 0xff, ray);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
            if ((at.x & 1) == 0) q.CommitNonOpaqueTriangleHit();
        } else if (q.CandidateProceduralPrimitiveNonOpaque()) {
            float2 c = q.CandidateObjectRayOrigin().xy - 2;
            if (dot(c, c) < 2) q.CommitProceduralPrimitiveHit(1.5);
        }
    }
    uint4 value = 0;
    if (q.CommittedStatus() != COMMITTED_NOTHING) {
        value.x = 100 * q.CommittedStatus() + 10 * q.CommittedInstanceID() + q.CommittedPrimitiveIndex() + 1000 * q.CommittedInstanceIndex() +
            10000 * q.CommittedInstanceContributionToHitGroupIndex() + 100000 * q.CommittedGeometryIndex();
        value.y = uint(q.CommittedRayT() * 100 + 0.5);
        value.z = uint((q.CommittedObjectToWorld3x4()[0][3] + 10 * q.CommittedObjectToWorld3x4()[1][3]) * 10 + 0.5) +
            (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT && q.CommittedTriangleFrontFace() ? 10000 : 0);
        // Twice the hit's barycentrics' sum in the triangle's quarters, exact at pixels' centres.
        value.w = q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? uint((q.CommittedTriangleBarycentrics().x + q.CommittedTriangleBarycentrics().y) * 8 + 0.5) : 99;
    }
    result[at.y * 8 + at.x] = value;
}
