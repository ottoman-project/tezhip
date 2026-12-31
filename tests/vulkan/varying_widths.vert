#version 450
// tests/vulkan/varying_widths.c: a full-screen triangle writing wider varyings than its fragment
// stage reads.
layout(location = 0) out vec4 a;
layout(location = 1) flat out ivec3 b;
layout(location = 2) out vec2 c;
void main() {
    vec2 corner = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
    a = vec4(0.25, 0.5, 0.75, 1.0);
    b = ivec3(7, 8, 9);
    c = vec2(0.125, 0.875);
}
