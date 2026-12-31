#version 450
// tests/vulkan/patch_points.c's control stage: a quad of the patch's first four control points, and
// the patch's size (gl_PatchVerticesIn, which the draw sets) for its color.
layout(vertices = 4) out;
layout(location = 0) patch out float points;
void main() {
    gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position;
    if (gl_InvocationID == 0) {
        points = float(gl_PatchVerticesIn);
        gl_TessLevelOuter[0] = 1.0; gl_TessLevelOuter[1] = 1.0; gl_TessLevelOuter[2] = 1.0; gl_TessLevelOuter[3] = 1.0;
        gl_TessLevelInner[0] = 1.0; gl_TessLevelInner[1] = 1.0;
    }
}
