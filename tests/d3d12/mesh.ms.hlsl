// tests/d3d12/mesh.c's mesh stage: thread group g draws a 4 x 4 pixel square at x = 4s of an 8 x 4
// target, s = g + k.w, as two triangles (upper left, lower right). Each vertex carries VAL = k.y + s,
// each primitive PRIM = base + 16s + its index, base k.x, or the amplification stage's payload with
// PAYLOAD. Built by tests/d3d12/mesh_dxil.py.
#define RS "RootConstants(num32BitConstants=4, b0)"
struct V {
    float4 pos : SV_Position;
    uint v : VAL;
#ifdef DISTANCES
    float2 edges : SV_ClipDistance;
    float side : SV_CullDistance;
#endif
};
struct P { uint p : PRIM; };
struct Payload { uint base; };
cbuffer K : register(b0) { uint4 k; };
[RootSignature(RS)] [outputtopology("triangle")] [numthreads(4, 1, 1)]
void main(uint i : SV_GroupThreadID, uint g : SV_GroupID,
#ifdef PAYLOAD
    in payload Payload pl,
#endif
    out vertices V verts[4], out indices uint3 tris[2], out primitives P prims[2])
{
#ifdef PAYLOAD
    uint base = pl.base;
#else
    uint base = k.x;
#endif
    SetMeshOutputCounts(4, 2);
    g += k.w;
    float px = 4.0 * g + 4.0 * (i & 1);
    float py = 4.0 * (i >> 1);
    verts[i].pos = float4(px / 4.0 - 1.0, 1.0 - py / 2.0, 0, 1);
    verts[i].v = k.y + g;
#ifdef DISTANCES
    // Cut the first column and row off the left square. Cull the right one entirely.
    verts[i].edges = float2(px - 1.0, py - 1.0);
    verts[i].side = g == 0 ? 1.0 : -1.0;
#endif
    if (i < 2) {
        tris[i] = i == 0 ? uint3(0, 1, 2) : uint3(1, 3, 2);
        prims[i].p = base + 16 * g + i;
    }
}
