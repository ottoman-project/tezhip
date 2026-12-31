#version 450
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
// tessellation.tesc's control points, tags and levels, its tags also carried as 64-bit integers
// (TEZHIP_TESSELLATION_WIDE): a three-component vector a control point (two locations) with a
// uint after it, and a patch's three-component vector, which tessellation_wide_quads.tese checks.
layout(vertices = 4) out;
layout(location = 0) flat in uint vtag[];
layout(location = 0) flat out uint ctag[];
layout(location = 1) flat out i64vec3 wtag[];
layout(location = 3) flat out uint after[];
layout(location = 4) patch out uint ptag;
layout(location = 5) patch out i64vec3 pwide;
layout(push_constant) uniform Push { float level; float scale; } push;
void main() {
    int i = min(gl_InvocationID, gl_PatchVerticesIn - 1);
    gl_out[gl_InvocationID].gl_Position = gl_in[i].gl_Position;
    ctag[gl_InvocationID] = vtag[i];
    int64_t t = int64_t(vtag[i]);
    wtag[gl_InvocationID] = i64vec3((t << 33) | 5l, -t - 0x100000000l, t * 0x100000001l);
    after[gl_InvocationID] = vtag[i] + 7u;
    barrier();
    if (gl_InvocationID == 0) {
        uint sum = 0u;
        for (int k = 0; k < 4; ++k) sum += ctag[k];
        ptag = sum * 10u + uint(gl_PrimitiveID);
        int64_t p = int64_t(ptag);
        pwide = i64vec3(p << 31, -p, p * 0x10001l);
        float outer = vtag[0] % 100u == 9u ? 0.0 : push.level;
        gl_TessLevelOuter[0] = outer;
        gl_TessLevelOuter[1] = outer;
        gl_TessLevelOuter[2] = outer;
        gl_TessLevelOuter[3] = outer;
        gl_TessLevelInner[0] = push.level;
        gl_TessLevelInner[1] = push.level;
    }
}
