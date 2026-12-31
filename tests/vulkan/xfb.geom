#version 450
// tests/vulkan/xfb.c's geometry stage: two invocations a triangle, each emitting a strip of 2 to 4 vertices (none, one
// or two triangles, by primitive and invocation) and invocation 1 a second strip of one triangle, each vertex
// capturing (its corner's vertex index, its instance, its primitive, invocation * 100 + its place) to buffer 0 and its
// place in its strip to buffer 1.
layout(triangles, invocations = 2) in;
layout(triangle_strip, max_vertices = 7) out;
layout(location = 0) in vec4 ids[];
layout(location = 0, xfb_buffer = 0, xfb_offset = 0, xfb_stride = 16) out vec4 value;
layout(location = 1, xfb_buffer = 1, xfb_offset = 0, xfb_stride = 4) out float tag;
void main() {
    int n = 2 + (gl_PrimitiveIDIn + gl_InvocationID) % 3;
    for (int k = 0; k < n; ++k) {
        value = vec4(ids[k % 3].x, ids[0].y, float(gl_PrimitiveIDIn), float(gl_InvocationID * 100 + k));
        tag = float(k);
        gl_Position = gl_in[k % 3].gl_Position;
        EmitVertex();
    }
    EndPrimitive();
    if (gl_InvocationID == 1) {
        for (int k = 0; k < 3; ++k) {
            value = vec4(ids[k].x, ids[0].y, float(gl_PrimitiveIDIn), float(200 + k));
            tag = float(10 + k);
            gl_Position = gl_in[k].gl_Position;
            EmitVertex();
        }
    }
}
