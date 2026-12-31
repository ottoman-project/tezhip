#version 450
// tests/vulkan/xfb.c's geometry stage after tessellation: two invocations a tessellated triangle, the first passing it
// through (its vertices in order) and capturing the evaluation stage's values, the second emitting nothing.
layout(triangles, invocations = 2) in;
layout(triangle_strip, max_vertices = 3) out;
layout(location = 0) in vec4 coord_in[];
layout(location = 1) in vec2 source_in[];
layout(location = 0, xfb_buffer = 0, xfb_offset = 0, xfb_stride = 16) out vec4 coord;
layout(location = 1, xfb_buffer = 1, xfb_offset = 0, xfb_stride = 8) out vec2 source;
void main() {
    if (gl_InvocationID != 0) return;
    for (int k = 0; k < 3; ++k) {
        coord = coord_in[k];
        source = source_in[k];
        gl_Position = gl_in[k].gl_Position;
        EmitVertex();
    }
}
