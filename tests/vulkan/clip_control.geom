#version 450
// tests/vulkan/clip_control.c's geometry stage (its geometry mode): each triangle as it comes, so the clip z
// remap applies at its emits.
layout(triangles) in;
layout(triangle_strip, max_vertices = 3) out;
void main() {
    for (int i = 0; i < 3; ++i) { gl_Position = gl_in[i].gl_Position; EmitVertex(); }
    EndPrimitive();
}
