#version 450
// tests/vulkan/tess_origin.c's control stage: the control points as they come, every level 2.
layout(vertices = 4) out;
void main() {
    gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position;
    if (gl_InvocationID == 0) {
        gl_TessLevelOuter[0] = 2.0; gl_TessLevelOuter[1] = 2.0; gl_TessLevelOuter[2] = 2.0; gl_TessLevelOuter[3] = 2.0;
        gl_TessLevelInner[0] = 2.0; gl_TessLevelInner[1] = 2.0;
    }
}
