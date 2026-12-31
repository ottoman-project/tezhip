#version 450
// Four output control points for patches of three or four: each invocation copies its input's
// (the last for an invocation past the patch), then invocation 0 reads all four after a barrier
// into the patch's tag and sets the levels from push constants, a patch whose first tag is 9
// (any instance) culled by a zero outer level.
layout(vertices = 4) out;
layout(location = 0) flat in uint vtag[];
layout(location = 0) flat out uint ctag[];
layout(location = 1) patch out uint ptag;
layout(push_constant) uniform Push { float level; float scale; } push;
void main() {
    int i = min(gl_InvocationID, gl_PatchVerticesIn - 1);
    gl_out[gl_InvocationID].gl_Position = gl_in[i].gl_Position;
    ctag[gl_InvocationID] = vtag[i];
    barrier();
    if (gl_InvocationID == 0) {
        uint sum = 0u;
        for (int k = 0; k < 4; ++k) sum += ctag[k];
        ptag = sum * 10u + uint(gl_PrimitiveID);
        float outer = vtag[0] % 100u == 9u ? 0.0 : push.level;
        gl_TessLevelOuter[0] = outer;
        gl_TessLevelOuter[1] = outer;
        gl_TessLevelOuter[2] = outer;
        gl_TessLevelOuter[3] = outer;
        gl_TessLevelInner[0] = push.level;
        gl_TessLevelInner[1] = push.level;
    }
}
