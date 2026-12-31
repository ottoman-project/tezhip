// Geometry and tessellation shapes of real renderers, which stages.c times.
struct Particle { float4 at; float4 tint; float4 spin; };
cbuffer Frame : register(b0) { float4 view[4]; float4 light[4]; float4 bones[192]; };
StructuredBuffer<Particle> particles : register(t0);
Texture2D<float> height : register(t1);
SamplerState linear_clamp : register(s0);

struct Point { float4 at : POSITION; float4 tint : COLOR; float4 spin : SPIN; uint id : ID; };
struct Corner { float4 position : SV_Position; float4 tint : COLOR; };

float4 project(float4 p) { return float4(dot(p, view[0]), dot(p, view[1]), dot(p, view[2]), dot(p, view[3])); }

// Particles: the vertex stage reads one, the geometry stage makes its quad.
Point vs_particle(uint id : SV_VertexID) { Particle p = particles[id & 16383]; Point o; o.at = p.at; o.tint = p.tint; o.spin = p.spin; o.id = id; return o; }
Point vs_id(uint id : SV_VertexID) { Point o; o.at = 0; o.tint = 0; o.spin = 0; o.id = id; return o; }
[maxvertexcount(4)] void gs_quad(point Point p[1], inout TriangleStream<Corner> s) {
    for (uint k = 0; k < 4; k++) { float2 c = float2(k & 1, k >> 1) * 0.01 - 0.005; Corner o; o.position = project(p[0].at + float4(c * p[0].spin.x, 0, 0)); o.tint = p[0].tint * light[k]; s.Append(o); }
}
// The same, the geometry stage reading the particle.
[maxvertexcount(4)] void gs_fetch(point Point p[1], inout TriangleStream<Corner> s) {
    Particle q = particles[p[0].id & 16383];
    for (uint k = 0; k < 4; k++) { float2 c = float2(k & 1, k >> 1) * 0.01 - 0.005; Corner o; o.position = project(q.at + float4(c * q.spin.x, 0, 0)); o.tint = q.tint * light[k]; s.Append(o); }
}
// Skinned triangles through a geometry stage: four bones a vertex by index, the face lit once.
float3 skinned(float4 q, uint n) { float3 p = 0; [unroll] for (uint k = 0; k < 4; k++) { uint b = ((n * 7 + k * 13) & 63) * 3; p += 0.25 * float3(dot(q, bones[b]), dot(q, bones[b + 1]), dot(q, bones[b + 2])); } return p; }
Point vs_skin(uint id : SV_VertexID) { Point o; o.at = float4(skinned(float4(id % 97, id % 89, id % 83, 90) / 90, id), 1); o.tint = 1; o.spin = 1; o.id = id; return o; }
[maxvertexcount(3)] void gs_face(triangle Point p[3], inout TriangleStream<Corner> s) {
    float3 n = normalize(cross(p[1].at.xyz - p[0].at.xyz, p[2].at.xyz - p[0].at.xyz) + 1e-6); float4 c = light[3];
    [unroll] for (int l = 0; l < 3; l++) c += light[l] * saturate(dot(n, light[l].xyz));
    for (int k = 0; k < 3; k++) { Corner o; o.position = project(p[k].at); o.tint = c; s.Append(o); }
}

struct Factors { float edge[4] : SV_TessFactor; float inside[2] : SV_InsideTessFactor; };
Factors hs_patch() { Factors f; f.edge[0] = f.edge[1] = f.edge[2] = f.edge[3] = view[3].y + 16; f.inside[0] = f.inside[1] = view[3].y + 16; return f; }
[domain("quad")] [partitioning("integer")] [outputtopology("triangle_cw")] [outputcontrolpoints(4)] [patchconstantfunc("hs_patch")]
Point hs_main(InputPatch<Point, 4> p, uint k : SV_OutputControlPointID) { return p[k]; }
Point vs_corner(uint id : SV_VertexID) { Point o; uint patch = id >> 2; o.at = float4(patch % 64 + (id & 1), patch / 64 + ((id >> 1) & 1), 0, 32) / 32; o.tint = 1; o.spin = 1; o.id = id; return o; }
float4 corner(const OutputPatch<Point, 4> p, float2 uv) { return lerp(lerp(p[0].at, p[1].at, uv.x), lerp(p[2].at, p[3].at, uv.x), uv.y); }
// Displaced terrain: the height sampled, projected and lit from constants.
[domain("quad")] Corner ds_sampled(Factors f, float2 uv : SV_DomainLocation, const OutputPatch<Point, 4> p) {
    float4 at = corner(p, uv); at.z += height.SampleLevel(linear_clamp, at.xy, 0); Corner o; o.position = project(at); o.tint = light[0] * at.z + light[1]; return o;
}
// The same loading four texels, as terrain with exact heights and normals does.
[domain("quad")] Corner ds_loaded(Factors f, float2 uv : SV_DomainLocation, const OutputPatch<Point, 4> p) {
    float4 at = corner(p, uv); int2 t = int2(at.xy * 500); float a = height.Load(int3(t, 0)), b = height.Load(int3(t + int2(1, 0), 0)), c = height.Load(int3(t + int2(0, 1), 0)), d = height.Load(int3(t + 1, 0));
    at.z += (a + b + c + d) * 0.25; float3 n = normalize(float3(a - b, a - c, 1)); Corner o; o.position = project(at); o.tint = light[0] * dot(n, light[1].xyz) + light[2]; return o;
}
// Its vertices' data in a structured buffer.
[domain("quad")] Corner ds_buffer(Factors f, float2 uv : SV_DomainLocation, const OutputPatch<Point, 4> p) {
    float4 at = corner(p, uv); uint2 t = uint2(at.xy * 60); Particle q = particles[(t.y * 128 + t.x) & 16383]; Particle r = particles[(t.y * 128 + t.x + 1) & 16383];
    at.z += q.at.x + r.at.y; Corner o; o.position = project(at); o.tint = q.tint * light[0] + r.tint; return o;
}
// Skinned characters, tessellated: each vertex skinned by four bones by index.
[domain("quad")] Corner ds_skin(Factors f, float2 uv : SV_DomainLocation, const OutputPatch<Point, 4> p) {
    float4 at = corner(p, uv); at.xyz += skinned(at, uint(at.x * 60)) * 0.01; Corner o; o.position = project(at); o.tint = light[0] * at.z + light[1]; return o;
}
// A geometry stage after them: each face tinted from constants.
[maxvertexcount(3)] void gs_through(triangle Corner p[3], uint id : SV_PrimitiveID, inout TriangleStream<Corner> s) { float4 c = light[id & 3]; for (int k = 0; k < 3; k++) { Corner o = p[k]; o.tint *= c; s.Append(o); } }
float4 ps_main(Corner i) : SV_Target { return i.tint; }
